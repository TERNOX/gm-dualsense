// DualSense HID output for GameMaker (Windows). Adaptive triggers + rumble over USB or Bluetooth,
// independent of Steam / XInput. Exposed through GameMaker's external_define (cdecl, doubles only).
//
//   ds_open()                       -> 1 if a DualSense was found and opened, else 0 (safe to call again)
//   ds_connected()                  -> 1 while the handle is alive
//   ds_trigger(side, mode, a, b, c) -> side 0 = L2, 1 = R2; mode 0 off, 1 feedback(position 0-9, strength 0-8),
//                                      2 weapon(start 2-7, end start+1..8, strength 0-8), 3 vibration(position 0-9,
//                                      amplitude 0-8, frequency Hz). Same semantics as ps5_gamepad_set_trigger_effect_*.
//   ds_rumble(left, right)          -> body motors 0..1
//   ds_close()
//
// Report layout follows the Linux hid-playstation driver (common block) and the community trigger-effect
// encodings (Nielk1 TriggerEffectGenerator). BT reports carry a CRC32 over 0xA2 + payload.

#include <windows.h>
#include <hidsdi.h>
#include <setupapi.h>
#include <stdint.h>
#include <string.h>

#pragma comment(lib, "hid.lib")
#pragma comment(lib, "setupapi.lib")

#define DS_EXPORT extern "C" __declspec(dllexport)

static HANDLE g_dev = INVALID_HANDLE_VALUE;
static bool g_bt = false;
static DWORD g_out_len = 48;   // output report length from the device caps (USB 48 or 64, BT 78)
static uint8_t g_seq = 0;
static uint8_t g_motor_l = 0, g_motor_r = 0;
static uint8_t g_trig[2][11];   // [side][0] = mode, [1..10] = params
// Vibration mode. The firmware has two mutually exclusive paths for the voice-coil actuators (measured on the
// dev pad): a report carrying valid_flag0 0x03 / valid_flag2 0x04 ("classic rumble style haptics" in the Linux
// driver) switches it to motor emulation and silences the USB audio haptics; a report WITHOUT those bits
// switches it back to audio haptics and the motor bytes are then ignored. Bluetooth has no audio endpoint, so
// classic stays on there; over USB dualsense_haptic.cpp flips to audio mode and renders rumble itself.
static bool g_audio = false;   // lab: ds_audio_enable (no effect)
static bool g_classic = true;
static volatile bool g_ovr_on = false; static volatile uint8_t g_ovr_l = 0, g_ovr_r = 0;   // envelope engine overrides the motors
static void ds_reader_start(); static void ds_reader_stop();

static uint32_t crc32_update(uint32_t crc, const uint8_t* data, size_t len) {
	static uint32_t table[256]; static bool init = false;
	if (!init) { for (uint32_t i = 0; i < 256; i++) { uint32_t c = i; for (int k = 0; k < 8; k++) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1); table[i] = c; } init = true; }
	crc = ~crc;
	for (size_t i = 0; i < len; i++) crc = table[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
	return ~crc;
}

static bool ds_send() {
	if (g_dev == INVALID_HANDLE_VALUE) return false;
	uint8_t common[47]; memset(common, 0, sizeof(common));
	common[0] = (g_classic ? 0x03 : 0x00) | 0x0C;   // valid_flag0: [compatible vibration | haptics select] | right trigger | left trigger
	common[1] = 0x00;
	common[2] = g_ovr_on ? g_ovr_r : g_motor_r;
	common[3] = g_ovr_on ? g_ovr_l : g_motor_l;
	memcpy(&common[10], g_trig[1], 11);   // right trigger: mode + 10 params
	memcpy(&common[21], g_trig[0], 11);   // left trigger
	// NOTE (measured on the dev pad): flag0 0x20 is the SPEAKER VOLUME valid bit (setting it with volume 0 muted
	// the speaker), not a "haptics select"; no public bit combination made the USB audio rear pair drive the
	// actuators. g_audio therefore changes nothing — kept so the lab can experiment without touching the game.
	(void)g_audio;
	common[38] = g_classic ? 0x04 : 0x00;   // valid_flag2: compatible vibration 2 (newer firmware keeps rumble on the classic path)
	uint8_t report[80]; memset(report, 0, sizeof(report));
	DWORD len;
	if (g_bt) {
		report[0] = 0x31;
		report[1] = (uint8_t)((g_seq++ << 4) & 0xF0); if (g_seq > 15) g_seq = 0;
		report[2] = 0x10;      // DS_OUTPUT_TAG
		memcpy(&report[3], common, 47);
		uint8_t seed = 0xA2;
		uint32_t crc = crc32_update(0, &seed, 1);
		crc = crc32_update(crc, report, 74);
		report[74] = (uint8_t)(crc); report[75] = (uint8_t)(crc >> 8); report[76] = (uint8_t)(crc >> 16); report[77] = (uint8_t)(crc >> 24);
		len = (g_out_len >= 78 && g_out_len <= 80) ? g_out_len : 78;
	} else {
		report[0] = 0x02;
		memcpy(&report[1], common, 47);
		len = (g_out_len >= 48 && g_out_len <= 78) ? g_out_len : 48;   // exactly what the device declares
	}
	DWORD written = 0;
	BOOL ok = WriteFile(g_dev, report, len, &written, NULL);
	if (!ok) { CloseHandle(g_dev); g_dev = INVALID_HANDLE_VALUE; ds_reader_stop(); return false; }
	return true;
}

DS_EXPORT double ds_close() {
	ds_reader_stop();
	if (g_dev != INVALID_HANDLE_VALUE) {
		memset(g_trig, 0, sizeof(g_trig)); g_motor_l = g_motor_r = 0;
		for (int s = 0; s < 2; s++) g_trig[s][0] = 0x05;   // reset triggers before leaving
		ds_send();
		if (g_dev != INVALID_HANDLE_VALUE) CloseHandle(g_dev);
		g_dev = INVALID_HANDLE_VALUE;
	}
	return 1;
}

DS_EXPORT double ds_open() {
	if (g_dev != INVALID_HANDLE_VALUE) return 1;
	GUID hidGuid; HidD_GetHidGuid(&hidGuid);
	HDEVINFO set = SetupDiGetClassDevsW(&hidGuid, NULL, NULL, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
	if (set == INVALID_HANDLE_VALUE) return 0;
	SP_DEVICE_INTERFACE_DATA ifd; ifd.cbSize = sizeof(ifd);
	for (DWORD i = 0; SetupDiEnumDeviceInterfaces(set, NULL, &hidGuid, i, &ifd); i++) {
		DWORD need = 0; SetupDiGetDeviceInterfaceDetailW(set, &ifd, NULL, 0, &need, NULL);
		if (!need) continue;
		PSP_DEVICE_INTERFACE_DETAIL_DATA_W det = (PSP_DEVICE_INTERFACE_DETAIL_DATA_W)malloc(need);
		det->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
		if (!SetupDiGetDeviceInterfaceDetailW(set, &ifd, det, need, NULL, NULL)) { free(det); continue; }
		HANDLE h = CreateFileW(det->DevicePath, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
		free(det);
		if (h == INVALID_HANDLE_VALUE) continue;
		HIDD_ATTRIBUTES attr; attr.Size = sizeof(attr);
		if (HidD_GetAttributes(h, &attr) && attr.VendorID == 0x054C && (attr.ProductID == 0x0CE6 || attr.ProductID == 0x0DF2)) {
			PHIDP_PREPARSED_DATA pp = NULL; HIDP_CAPS caps; bool isBt = false;
			if (HidD_GetPreparsedData(h, &pp)) {
				if (HidP_GetCaps(pp, &caps) == HIDP_STATUS_SUCCESS) { isBt = (caps.InputReportByteLength > 64); g_out_len = caps.OutputReportByteLength; }   // USB 64, BT 78
				HidD_FreePreparsedData(pp);
			}
			g_dev = h; g_bt = isBt; g_seq = 0;
			memset(g_trig, 0, sizeof(g_trig)); g_motor_l = g_motor_r = 0;
			ds_reader_start();
			if (g_bt) g_classic = true;   // no audio endpoint over Bluetooth: never leave a stale audio mode behind
			ds_send();   // establish the current vibration mode (classic / audio) right away
			break;
		}
		CloseHandle(h);
	}
	SetupDiDestroyDeviceInfoList(set);
	return (g_dev != INVALID_HANDLE_VALUE) ? 1 : 0;
}


// ---------------------------------------------------------------------------------------------------------
// Touchpad: the input report carries two touch points. A reader thread keeps the latest state so the game
// can poll it (ds_touch_active / ds_touch_x / ds_touch_y, pad units 0..1919 x 0..1079).
//   USB input report 0x01: touch0 at bytes 33..36 ; BT input report 0x31: same layout shifted by +1 (data
//   starts at byte 2 instead of 1). byte0 = id (bit7 set = NOT touching), then 12-bit x / 12-bit y packed.
static HANDLE g_rthread = NULL; static volatile bool g_rrun = false;
static volatile int g_tx = 0, g_ty = 0, g_tactive = 0;
static DWORD WINAPI ds_reader(LPVOID) {
	uint8_t buf[128];
	while (g_rrun && g_dev != INVALID_HANDLE_VALUE) {
		DWORD got = 0;
		if (!ReadFile(g_dev, buf, sizeof(buf), &got, NULL)) {
			DWORD err = GetLastError();
			if (!g_rrun || err == ERROR_OPERATION_ABORTED) break;
			// the pad went away: drop the handle so ds_connected() reports it and the GML retry path reopens
			g_tactive = 0; HANDLE h = g_dev; g_dev = INVALID_HANDLE_VALUE; if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
			break;
		}
		int base = -1;
		if (got >= 37 && buf[0] == 0x01) base = 1;          // USB
		else if (got >= 38 && buf[0] == 0x31) base = 2;     // Bluetooth
		if (base < 0) continue;
		const uint8_t* t = &buf[base + 32];                  // touch point 0
		int active = (t[0] & 0x80) ? 0 : 1;
		int x = t[1] | ((t[2] & 0x0F) << 8);
		int y = (t[2] >> 4) | (t[3] << 4);
		g_tactive = active; if (active) { g_tx = x; g_ty = y; }
	}
	return 0;
}
static void ds_reader_start() { if (g_rthread) return; g_rrun = true; g_rthread = CreateThread(NULL, 0, ds_reader, NULL, 0, NULL); }
static void ds_reader_stop() { if (!g_rthread) return; g_rrun = false; if (g_dev != INVALID_HANDLE_VALUE) CancelIoEx(g_dev, NULL); WaitForSingleObject(g_rthread, 500); CloseHandle(g_rthread); g_rthread = NULL; g_tactive = 0; }
DS_EXPORT double ds_touch_active() { return g_tactive; }
DS_EXPORT double ds_touch_x() { return g_tx; }
DS_EXPORT double ds_touch_y() { return g_ty; }

/// Enable the pad's audio path in the HID report (speaker + haptics volume up) and resend.
DS_EXPORT double ds_audio_enable(double on) { g_audio = on >= 0.5; return ds_send() ? 1 : 0; }
DS_EXPORT double ds_classic(double on) { g_classic = on >= 0.5; return ds_send() ? 1 : 0; }   // select classic (1) / audio (0) haptics
DS_EXPORT double ds_classic_mode() { return g_classic ? 1 : 0; }

DS_EXPORT double ds_connected() { return (g_dev != INVALID_HANDLE_VALUE) ? 1 : 0; }
DS_EXPORT double ds_is_bluetooth() { return g_bt ? 1 : 0; }
DS_EXPORT double ds_report_len() { return g_out_len; }

static int clampi(double v, int lo, int hi) { int x = (int)(v + 0.5); return x < lo ? lo : (x > hi ? hi : x); }

/// Envelope engine: override the motors (on = 1) with l/r 0..1 and resend.
DS_EXPORT double ds_motor_override(double on, double l, double r) {
	g_ovr_on = on >= 0.5; g_ovr_l = (uint8_t)clampi(l * 255.0, 0, 255); g_ovr_r = (uint8_t)clampi(r * 255.0, 0, 255);
	return ds_send() ? 1 : 0;
}

DS_EXPORT double ds_trigger(double side, double mode, double a, double b, double c) {
	int s = (side >= 0.5) ? 1 : 0;
	uint8_t* t = g_trig[s]; memset(t, 0, 11);
	int m = (int)mode;
	if (m == 1) {                       // feedback: position 0-9, strength 0-8 (0 = off)
		int pos = clampi(a, 0, 9), str = clampi(b, 0, 8);
		if (str == 0) { t[0] = 0x05; }
		else {
			uint8_t force = (uint8_t)((str - 1) & 7); uint32_t forceZones = 0; uint16_t active = 0;
			for (int i = pos; i < 10; i++) { forceZones |= (uint32_t)force << (3 * i); active |= (uint16_t)(1 << i); }
			t[0] = 0x21; t[1] = active & 0xFF; t[2] = active >> 8;
			t[3] = forceZones & 0xFF; t[4] = (forceZones >> 8) & 0xFF; t[5] = (forceZones >> 16) & 0xFF; t[6] = (forceZones >> 24) & 0xFF;
		}
	} else if (m == 2) {                // weapon: start 2-7, end start+1..8, strength 0-8
		int st = clampi(a, 2, 7), en = clampi(b, st + 1, 8), str = clampi(c, 0, 8);
		if (str == 0) { t[0] = 0x05; }
		else { uint16_t ss = (uint16_t)((1 << st) | (1 << en)); t[0] = 0x25; t[1] = ss & 0xFF; t[2] = ss >> 8; t[3] = (uint8_t)(str - 1); }
	} else if (m == 3) {                // vibration: position 0-9, amplitude 0-8, frequency Hz
		int pos = clampi(a, 0, 9), amp = clampi(b, 0, 8), freq = clampi(c, 0, 255);
		if (amp == 0 || freq == 0) { t[0] = 0x05; }
		else {
			uint8_t sv = (uint8_t)((amp - 1) & 7); uint32_t zones = 0; uint16_t active = 0;
			for (int i = pos; i < 10; i++) { zones |= (uint32_t)sv << (3 * i); active |= (uint16_t)(1 << i); }
			t[0] = 0x26; t[1] = active & 0xFF; t[2] = active >> 8;
			t[3] = zones & 0xFF; t[4] = (zones >> 8) & 0xFF; t[5] = (zones >> 16) & 0xFF; t[6] = (zones >> 24) & 0xFF;
			t[9] = (uint8_t)freq;
		}
	} else {
		t[0] = 0x05;                    // off / reset
	}
	return ds_send() ? 1 : 0;
}

DS_EXPORT double ds_haptic_rumble(double l, double r);   // dualsense_haptic.cpp
DS_EXPORT double ds_rumble(double left, double right) {
	g_motor_l = (uint8_t)clampi(left * 255.0, 0, 255);
	g_motor_r = (uint8_t)clampi(right * 255.0, 0, 255);
	if (!g_classic) { ds_haptic_rumble(left, right); return (g_dev != INVALID_HANDLE_VALUE) ? 1 : 0; }   // audio mode: tones on the actuators, motor bytes are ignored by the firmware
	return ds_send() ? 1 : 0;
}

DS_EXPORT double ds_haptic_close();   // dualsense_haptic.cpp
BOOL APIENTRY DllMain(HMODULE, DWORD reason, LPVOID) { if (reason == DLL_PROCESS_DETACH) { ds_haptic_close(); ds_close(); } return TRUE; }
