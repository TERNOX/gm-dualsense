// Haptic audio for the DualSense (USB only). On Windows the pad exposes a 4-channel audio endpoint:
// front pair = speaker, rear pair = the two voice-coil haptic actuators. Playing the game's haptic clips
// ("_v" sounds from the PS5 build) into the rear channels gives the PS5-style advanced vibration.
// Plain WASAPI shared-mode rendering; no Sony code.
//
//   ds_haptic_open()                   -> 1 when the DualSense audio endpoint was opened, 0 otherwise (BT has none)
//   ds_haptic_available()              -> 1 while open
//   ds_haptic_play(path, loop, gain)   -> voice id (0..3) or -1; path = 16-bit PCM WAV (mono or stereo, 1st channel)
//   ds_haptic_playing(id)              -> 1 while that voice plays
//   ds_haptic_stop(id) / ds_haptic_stop_all() / ds_haptic_close()
//   ds_haptic_master(gain)             -> master gain for the clips (the PS5 build's vibration emitter gain)
//   ds_haptic_rumble(l, r)             -> classic-style rumble rendered as tones on the left/right actuator
//   ds_haptic_rumble_tone(hz_l, hz_r)  -> tone frequencies for that (default 70 / 140 Hz)
// Opening the endpoint switches the pad to audio-haptics mode (ds_classic(0)); closing it restores classic.

#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <functiondiscoverykeys_devpkey.h>
#include <ks.h>
#include <ksmedia.h>
#include <endpointvolume.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#pragma comment(lib, "ole32.lib")

#define DS_EXPORT extern "C" __declspec(dllexport)
DS_EXPORT double ds_classic(double on);   // dualsense.cpp
static volatile float g_master = 1.f;
static volatile float g_rum_l = 0.f, g_rum_r = 0.f; static float g_rum_cl = 0.f, g_rum_cr = 0.f; static volatile float g_rum_fl = 70.f, g_rum_fr = 140.f; static double g_rum_pl = 0, g_rum_pr = 0;

struct HVoice { int16_t* data; size_t len; double pos; double step; bool loop; float gain; bool active; };
static HVoice g_voices[4];
static CRITICAL_SECTION g_hlock; static bool g_hlock_init = false;
static IAudioClient* g_hclient = NULL; static IAudioRenderClient* g_hrender = NULL;
static HANDLE g_hevent = NULL, g_hthread = NULL; static volatile bool g_hrun = false;
static WAVEFORMATEX* g_hfmt = NULL; static UINT32 g_hbuf = 0; static bool g_hfloat = false; static int g_hch = 0;
static volatile int g_route = 0;
static volatile bool g_halive = false;
static bool g_hexcl = false;   // render worker running (false after any failure)
static IAudioEndpointVolume* g_hvol = NULL; static float g_hvol_prev = -1.f; static BOOL g_hmute_prev = FALSE;   // 0 = rear pair (haptics), 1 = front pair (speaker), 2 = all channels

static void hlock_init() { if (!g_hlock_init) { InitializeCriticalSection(&g_hlock); g_hlock_init = true; } }

static DWORD WINAPI h_thread(LPVOID) {
	CoInitializeEx(NULL, COINIT_MULTITHREADED);
	if (FAILED(g_hclient->Start())) { g_halive = false; CoUninitialize(); return 0; }
	while (g_hrun) {
		if (WaitForSingleObject(g_hevent, 200) != WAIT_OBJECT_0) continue;
		UINT32 frames = g_hbuf;
		if (!g_hexcl) { UINT32 pad = 0; if (FAILED(g_hclient->GetCurrentPadding(&pad))) break; frames = g_hbuf - pad; if (frames == 0) continue; }
		BYTE* out = NULL; if (FAILED(g_hrender->GetBuffer(frames, &out))) break;
		EnterCriticalSection(&g_hlock);
		const double rate = g_hfmt->nSamplesPerSec, twopi = 6.283185307179586;
		for (UINT32 f = 0; f < frames; f++) {
			float mix = 0.f;
			for (int v = 0; v < 4; v++) {
				HVoice& vo = g_voices[v]; if (!vo.active) continue;
				size_t i = (size_t)vo.pos;
				if (i >= vo.len) { if (vo.loop) { vo.pos = 0; i = 0; } else { vo.active = false; continue; } }
				mix += (vo.data[i] / 32768.f) * vo.gain; vo.pos += vo.step;
			}
			mix *= g_master;
			// classic-style rumble as a tone per actuator; levels glide (~5 ms) so bursts don't click
			g_rum_cl += (g_rum_l - g_rum_cl) * 0.004f; g_rum_cr += (g_rum_r - g_rum_cr) * 0.004f;
			float tl = 0.f, tr = 0.f;
			if (g_rum_cl > 0.001f) { tl = (float)sin(g_rum_pl) * g_rum_cl; g_rum_pl += twopi * g_rum_fl / rate; if (g_rum_pl > twopi) g_rum_pl -= twopi; }
			if (g_rum_cr > 0.001f) { tr = (float)sin(g_rum_pr) * g_rum_cr; g_rum_pr += twopi * g_rum_fr / rate; if (g_rum_pr > twopi) g_rum_pr -= twopi; }
			float ml = mix + tl, mr = mix + tr;
			if (ml > 1.f) ml = 1.f; if (ml < -1.f) ml = -1.f; if (mr > 1.f) mr = 1.f; if (mr < -1.f) mr = -1.f;
			for (int c = 0; c < g_hch; c++) {
				// 4+ channels: rear pair = haptics (left, right), front pair (speaker) silent; fewer channels: everything
				float s = (c & 1) ? mr : ml;
				if (g_route >= 10) s = (c == g_route - 10) ? ml : 0.f;   // diagnostics: single channel
				else if (g_hch >= 4) { if (g_route == 0) s = (c >= 2 && c < 4) ? s : 0.f; else if (g_route == 1) s = (c < 2) ? s : 0.f; }
				if (g_hfloat) ((float*)out)[f * g_hch + c] = s;
				else ((int16_t*)out)[f * g_hch + c] = (int16_t)(s * 32767.f);
			}
		}
		LeaveCriticalSection(&g_hlock);
		g_hrender->ReleaseBuffer(frames, 0);
	}
	g_hclient->Stop();
	g_halive = false;
	CoUninitialize();
	return 0;
}

DS_EXPORT double ds_haptic_close() {
	g_rum_l = g_rum_r = 0.f;
	if (g_hthread) ds_classic(1);   // back to motor emulation
	if (g_hthread) { g_hrun = false; WaitForSingleObject(g_hthread, 1000); CloseHandle(g_hthread); g_hthread = NULL; }
	if (g_hrender) { g_hrender->Release(); g_hrender = NULL; }
	if (g_hclient) { g_hclient->Release(); g_hclient = NULL; }
	if (g_hevent) { CloseHandle(g_hevent); g_hevent = NULL; }
	if (g_hvol) { if (g_hvol_prev >= 0.f) { g_hvol->SetMasterVolumeLevelScalar(g_hvol_prev, NULL); g_hvol->SetMute(g_hmute_prev, NULL); } g_hvol->Release(); g_hvol = NULL; g_hvol_prev = -1.f; }
	if (g_hfmt) { CoTaskMemFree(g_hfmt); g_hfmt = NULL; }
	hlock_init(); EnterCriticalSection(&g_hlock);
	for (int v = 0; v < 4; v++) { if (g_voices[v].data) free(g_voices[v].data); g_voices[v].data = NULL; g_voices[v].active = false; }
	LeaveCriticalSection(&g_hlock);
	return 1;
}

DS_EXPORT double ds_haptic_available() { return (g_hthread && g_halive) ? 1 : 0; }
DS_EXPORT double ds_haptic_master(double gain) { g_master = (float)(gain < 0 ? 0 : (gain > 1 ? 1 : gain)); return 1; }
DS_EXPORT double ds_haptic_rumble(double l, double r) { g_rum_l = (float)(l < 0 ? 0 : (l > 1 ? 1 : l)); g_rum_r = (float)(r < 0 ? 0 : (r > 1 ? 1 : r)); return (g_hthread && g_halive) ? 1 : 0; }
DS_EXPORT double ds_haptic_rumble_tone(double hz_l, double hz_r) { if (hz_l > 0) g_rum_fl = (float)hz_l; if (hz_r > 0) g_rum_fr = (float)hz_r; return 1; }

DS_EXPORT double ds_haptic_open() {
	if (g_hthread && g_halive) return 1;
	if (g_hthread) ds_haptic_close();   // worker died (endpoint invalidated): clean up and retry
	hlock_init();
	CoInitializeEx(NULL, COINIT_MULTITHREADED);
	IMMDeviceEnumerator* en = NULL;
	if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), NULL, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&en))) return 0;
	IMMDeviceCollection* col = NULL; IMMDevice* dev = NULL;
	if (SUCCEEDED(en->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &col))) {
		UINT n = 0; col->GetCount(&n);
		for (UINT i = 0; i < n && !dev; i++) {
			IMMDevice* d = NULL; if (FAILED(col->Item(i, &d))) continue;
			IPropertyStore* ps = NULL;
			if (SUCCEEDED(d->OpenPropertyStore(STGM_READ, &ps))) {
				PROPVARIANT pv; PropVariantInit(&pv);
				if (SUCCEEDED(ps->GetValue(PKEY_Device_FriendlyName, &pv)) && pv.vt == VT_LPWSTR) {
					// only a DualSense endpoint ("DualSense Wireless Controller" on Windows); a DualShock 4 is just
					// "Wireless Controller" and has no haptic channels. (Several DualSenses: first match — see README.)
					if (wcsstr(pv.pwszVal, L"DualSense")) { dev = d; d = NULL; }
				}
				PropVariantClear(&pv); ps->Release();
			}
			if (d) d->Release();
		}
		col->Release();
	}
	en->Release();
	if (!dev) return 0;
	if (SUCCEEDED(dev->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, NULL, (void**)&g_hvol)) && g_hvol) {
		g_hvol->GetMasterVolumeLevelScalar(&g_hvol_prev); g_hvol->GetMute(&g_hmute_prev);
		g_hvol->SetMasterVolumeLevelScalar(1.0f, NULL); g_hvol->SetMute(FALSE, NULL);
	}
	HRESULT hr = dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, NULL, (void**)&g_hclient); dev->Release();
	if (FAILED(hr)) { g_hclient = NULL; ds_haptic_close(); return 0; }   // restores the endpoint volume too
	// Shared mode when the endpoint's mix format already has the 4 channels (the normal Windows setup: the rear
	// pair reaches the actuators fine - verified on the dev pad once the classic-rumble bits were dropped; an
	// earlier "shared drops the rear pair" finding was measured with those bits set). Exclusive 4-ch 16-bit PCM
	// is the fallback for endpoints whose shared format is stereo (e.g. "headphones" speaker configuration).
	g_hevent = CreateEventW(NULL, FALSE, FALSE, NULL);
	REFERENCE_TIME dur = 200000; // 20 ms
	bool excl = false;
	WAVEFORMATEX* mixfmt = NULL;
	bool shared_ok = SUCCEEDED(g_hclient->GetMixFormat(&mixfmt)) && mixfmt && mixfmt->nChannels >= 4;
	if (shared_ok) {
		CoTaskMemFree(mixfmt); mixfmt = NULL;
	} else {
		if (mixfmt) CoTaskMemFree(mixfmt);
		WAVEFORMATEXTENSIBLE wfx; memset(&wfx, 0, sizeof(wfx));
		wfx.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE; wfx.Format.nChannels = 4; wfx.Format.nSamplesPerSec = 48000;
		wfx.Format.wBitsPerSample = 16; wfx.Format.nBlockAlign = 8; wfx.Format.nAvgBytesPerSec = 48000 * 8; wfx.Format.cbSize = 22;
		wfx.Samples.wValidBitsPerSample = 16; wfx.dwChannelMask = 0x33; /* FL FR BL BR */
		wfx.SubFormat = KSDATAFORMAT_SUBTYPE_PCM;
		if (g_hclient->IsFormatSupported(AUDCLNT_SHAREMODE_EXCLUSIVE, (WAVEFORMATEX*)&wfx, NULL) == S_OK) {
			REFERENCE_TIME def = 0, mn = 0; g_hclient->GetDevicePeriod(&def, &mn);
			hr = g_hclient->Initialize(AUDCLNT_SHAREMODE_EXCLUSIVE, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, def, def, (WAVEFORMATEX*)&wfx, NULL);
			if (hr == AUDCLNT_E_BUFFER_SIZE_NOT_ALIGNED) {
				UINT32 fr = 0; g_hclient->GetBufferSize(&fr); g_hclient->Release(); g_hclient = NULL;
				// re-activate with the aligned period (standard WASAPI dance)
				IMMDeviceEnumerator* en2 = NULL; IMMDevice* d2 = NULL;
				if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), NULL, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&en2))) {
					IMMDeviceCollection* c2 = NULL; if (SUCCEEDED(en2->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &c2))) { UINT n2 = 0; c2->GetCount(&n2);
						for (UINT i = 0; i < n2 && !d2; i++) { IMMDevice* dd = NULL; if (FAILED(c2->Item(i, &dd))) continue; IPropertyStore* ps2 = NULL;
							if (SUCCEEDED(dd->OpenPropertyStore(STGM_READ, &ps2))) { PROPVARIANT pv2; PropVariantInit(&pv2);
								if (SUCCEEDED(ps2->GetValue(PKEY_Device_FriendlyName, &pv2)) && pv2.vt == VT_LPWSTR && wcsstr(pv2.pwszVal, L"DualSense")) { d2 = dd; dd = NULL; }
								PropVariantClear(&pv2); ps2->Release(); }
							if (dd) dd->Release(); }
						c2->Release(); }
					en2->Release(); }
				if (d2) { d2->Activate(__uuidof(IAudioClient), CLSCTX_ALL, NULL, (void**)&g_hclient); d2->Release(); }
				if (g_hclient) { REFERENCE_TIME per = (REFERENCE_TIME)(10000.0 * 1000 / 48000 * fr + 0.5); hr = g_hclient->Initialize(AUDCLNT_SHAREMODE_EXCLUSIVE, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, per, per, (WAVEFORMATEX*)&wfx, NULL); }
			}
			if (g_hclient && SUCCEEDED(hr)) { excl = true; g_hfmt = (WAVEFORMATEX*)CoTaskMemAlloc(sizeof(wfx)); memcpy(g_hfmt, &wfx, sizeof(wfx)); g_hch = 4; g_hfloat = false; }
		}
	}
	if (!excl) {
		if (!g_hclient) { ds_haptic_close(); return 0; }
		if (FAILED(g_hclient->GetMixFormat(&g_hfmt))) { ds_haptic_close(); return 0; }
		g_hch = g_hfmt->nChannels;
		if (g_hch < 4) { ds_haptic_close(); return 0; }   // no rear pair = no actuators on this endpoint (stereo/headphone mode)
		g_hfloat = (g_hfmt->wFormatTag == WAVE_FORMAT_IEEE_FLOAT) ||
			(g_hfmt->wFormatTag == WAVE_FORMAT_EXTENSIBLE && ((WAVEFORMATEXTENSIBLE*)g_hfmt)->SubFormat.Data1 == 3 /* KSDATAFORMAT_SUBTYPE_IEEE_FLOAT */);
		if (!g_hfloat && g_hfmt->wBitsPerSample != 16) { ds_haptic_close(); return 0; }
		hr = g_hclient->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, dur, 0, g_hfmt, NULL);
		if (FAILED(hr)) { ds_haptic_close(); return 0; }
	}
	g_hexcl = excl;
	g_hclient->SetEventHandle(g_hevent);
	g_hclient->GetBufferSize(&g_hbuf);
	if (FAILED(g_hclient->GetService(__uuidof(IAudioRenderClient), (void**)&g_hrender))) { ds_haptic_close(); return 0; }
	g_hrun = true; g_halive = true;
	g_hthread = CreateThread(NULL, 0, h_thread, NULL, 0, NULL);
	if (!g_hthread) { g_halive = false; ds_haptic_close(); return 0; }
	ds_classic(0);   // audio-haptics mode (no-op until the HID side is open; ds_open re-sends the current mode)
	return 1;
}

/// 0 = rear pair (haptic actuators, default), 1 = front pair (speaker), 2 = every channel.
DS_EXPORT double ds_haptic_route(double mode) { g_route = (int)mode; return 1; }

DS_EXPORT double ds_haptic_channels() { return g_hfmt ? g_hfmt->nChannels : 0; }
DS_EXPORT double ds_haptic_exclusive() { return g_hexcl ? 1 : 0; }

// Minimal RIFF/WAVE reader: 16-bit PCM, first channel only.
static size_t load_wav(const char* path, int16_t** out, int* rate) {
	FILE* f = NULL; if (fopen_s(&f, path, "rb") != 0 || !f) return 0;
	uint8_t hdr[12]; if (fread(hdr, 1, 12, f) != 12 || memcmp(hdr, "RIFF", 4) || memcmp(hdr + 8, "WAVE", 4)) { fclose(f); return 0; }
	int channels = 1, bits = 16; *rate = 48000; size_t count = 0; int16_t* data = NULL;
	for (;;) {
		uint8_t ch[8]; if (fread(ch, 1, 8, f) != 8) break;
		uint32_t sz = ch[4] | (ch[5] << 8) | (ch[6] << 16) | ((uint32_t)ch[7] << 24);
		if (!memcmp(ch, "fmt ", 4)) {
			uint8_t fmt[16]; if (fread(fmt, 1, 16, f) != 16) break; if (sz > 16) fseek(f, sz - 16, SEEK_CUR);
			channels = fmt[2] | (fmt[3] << 8); *rate = fmt[4] | (fmt[5] << 8) | (fmt[6] << 16) | (fmt[7] << 24); bits = fmt[14] | (fmt[15] << 8);
		} else if (!memcmp(ch, "data", 4)) {
			if (bits != 16 || channels < 1) break;
			size_t frames = sz / (2 * channels); data = (int16_t*)malloc(frames * 2); if (!data) break;
			int16_t* raw = (int16_t*)malloc(sz); if (!raw) { free(data); data = NULL; break; }
			size_t got = fread(raw, 1, sz, f); frames = got / (2 * channels);
			for (size_t i = 0; i < frames; i++) data[i] = raw[i * channels];
			free(raw); count = frames; break;
		} else fseek(f, sz + (sz & 1), SEEK_CUR);
	}
	fclose(f);
	*out = data; return count;
}

DS_EXPORT double ds_haptic_play(const char* path, double loop, double gain) {
	if (!g_hthread) return -1;
	int16_t* data = NULL; int rate = 48000;
	size_t n = load_wav(path, &data, &rate);
	if (!n) return -1;
	EnterCriticalSection(&g_hlock);
	int slot = -1;
	for (int v = 0; v < 4; v++) if (!g_voices[v].active) { slot = v; break; }
	if (slot < 0) {   // all busy: steal a one-shot (loops carry the continuous feel), else the one closest to its end
		double best = -1; for (int v = 0; v < 4; v++) if (!g_voices[v].loop) { double left = g_voices[v].len - g_voices[v].pos; if (slot < 0 || left < best) { slot = v; best = left; } }
		if (slot < 0) return -1;   // only loops playing: refuse rather than kill one (caller keeps its mapping valid)
	}
	if (g_voices[slot].data) free(g_voices[slot].data);
	g_voices[slot].data = data; g_voices[slot].len = n; g_voices[slot].pos = 0;
	g_voices[slot].step = (double)rate / (double)g_hfmt->nSamplesPerSec;
	g_voices[slot].loop = loop >= 0.5; g_voices[slot].gain = (float)(gain < 0 ? 0 : (gain > 1 ? 1 : gain));
	g_voices[slot].active = true;
	LeaveCriticalSection(&g_hlock);
	return slot;
}

DS_EXPORT double ds_haptic_stop(double id) {
	int v = (int)id; if (v < 0 || v > 3) return 0;
	hlock_init(); EnterCriticalSection(&g_hlock); g_voices[v].active = false; LeaveCriticalSection(&g_hlock); return 1;
}

DS_EXPORT double ds_haptic_stop_all() {
	hlock_init(); EnterCriticalSection(&g_hlock); for (int v = 0; v < 4; v++) g_voices[v].active = false; LeaveCriticalSection(&g_hlock); return 1;
}

DS_EXPORT double ds_haptic_playing(double id) {
	int v = (int)id; if (v < 0 || v > 3) return 0; return g_voices[v].active ? 1 : 0;
}


// ---------------------------------------------------------------------------------------------------------
// Envelope engine: the haptic clips rendered as a 100 Hz amplitude envelope on the classic motors (the
// DualSense renders legacy rumble on its voice-coil actuators, so the clip's texture survives). Used instead
// of the audio endpoint, which on this firmware/Windows only reaches the speaker.
//   ds_env_play(path, loop, gain, side)  side 0 = both motors, 1 = left, 2 = right  -> voice id or -1
//   ds_env_playing(id) / ds_env_stop(id) / ds_env_stop_all() / ds_env_active()
DS_EXPORT double ds_motor_override(double on, double l, double r);   // dualsense.cpp
DS_EXPORT double ds_audio_enable(double on);                          // dualsense.cpp
struct EVoice { float* env; size_t len; size_t pos; bool loop; float gain; int side; bool active; };
static EVoice g_ev[4]; static HANDLE g_ethread = NULL; static volatile bool g_erun = false;
static CRITICAL_SECTION g_elock; static bool g_elock_init = false;
static void elock_init() { if (!g_elock_init) { InitializeCriticalSection(&g_elock); g_elock_init = true; } }
static DWORD WINAPI e_thread(LPVOID) {
	bool was_on = false;
	while (g_erun) {
		float l = 0.f, r = 0.f; bool any = false;
		EnterCriticalSection(&g_elock);
		for (int v = 0; v < 4; v++) {
			EVoice& e = g_ev[v]; if (!e.active) continue;
			if (e.pos >= e.len) { if (e.loop) e.pos = 0; else { e.active = false; continue; } }
			float a = e.env[e.pos++] * e.gain; any = true;
			if (e.side != 2 && a > l) l = a; if (e.side != 1 && a > r) r = a;
		}
		LeaveCriticalSection(&g_elock);
		if (any) { ds_motor_override(1, l, r); was_on = true; }
		else if (was_on) { ds_motor_override(0, 0, 0); was_on = false; }
		Sleep(10);
	}
	if (was_on) ds_motor_override(0, 0, 0);
	return 0;
}
DS_EXPORT double ds_env_stop_all() { elock_init(); EnterCriticalSection(&g_elock); for (int v = 0; v < 4; v++) g_ev[v].active = false; LeaveCriticalSection(&g_elock); return 1; }
DS_EXPORT double ds_env_stop(double id) { int v = (int)id; if (v < 0 || v > 3) return 0; elock_init(); EnterCriticalSection(&g_elock); g_ev[v].active = false; LeaveCriticalSection(&g_elock); return 1; }
DS_EXPORT double ds_env_playing(double id) { int v = (int)id; if (v < 0 || v > 3) return 0; return g_ev[v].active ? 1 : 0; }
DS_EXPORT double ds_env_active() { for (int v = 0; v < 4; v++) if (g_ev[v].active) return 1; return 0; }
DS_EXPORT double ds_env_close() { if (g_ethread) { g_erun = false; WaitForSingleObject(g_ethread, 500); CloseHandle(g_ethread); g_ethread = NULL; } ds_env_stop_all(); return 1; }
DS_EXPORT double ds_env_play(const char* path, double loop, double gain, double side) {
	elock_init();
	int16_t* data = NULL; int rate = 48000; size_t n = load_wav(path, &data, &rate); if (!n) return -1;
	size_t win = (size_t)(rate / 100); if (win < 1) win = 1;
	size_t len = n / win; if (!len) { free(data); return -1; }
	float* env = (float*)malloc(len * sizeof(float)); float peak = 0.f;
	// peak per 10 ms window, normalised, noise floor removed, contrast raised: the motors follow the clip's
	// transients instead of a smoothed average (which felt like a flat buzz)
	for (size_t i = 0; i < len; i++) { double pk = 0; for (size_t k = 0; k < win; k++) { double x = fabs(data[i * win + k] / 32768.0); if (x > pk) pk = x; } env[i] = (float)pk; if (env[i] > peak) peak = env[i]; }
	free(data);
	if (peak > 0.f) for (size_t i = 0; i < len; i++) { float e = env[i] / peak; e = (e - 0.12f) / 0.88f; if (e < 0.f) e = 0.f; env[i] = (float)pow(e, 1.8); }
	EnterCriticalSection(&g_elock);
	int slot = -1; for (int v = 0; v < 4; v++) if (!g_ev[v].active) { slot = v; break; }
	if (slot < 0) { for (int v = 0; v < 4; v++) if (!g_ev[v].loop) { slot = v; break; } }
	if (slot < 0) { LeaveCriticalSection(&g_elock); free(env); return -1; }
	if (g_ev[slot].env) free(g_ev[slot].env);
	g_ev[slot].env = env; g_ev[slot].len = len; g_ev[slot].pos = 0; g_ev[slot].loop = loop >= 0.5;
	g_ev[slot].gain = (float)(gain < 0 ? 0 : (gain > 1 ? 1 : gain)); g_ev[slot].side = (int)side; g_ev[slot].active = true;
	LeaveCriticalSection(&g_elock);
	if (!g_ethread) { g_erun = true; g_ethread = CreateThread(NULL, 0, e_thread, NULL, 0, NULL); }
	return slot;
}
