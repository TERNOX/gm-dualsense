/// gm-dualsense — DualSense features for GameMaker on Windows through dualsense.dll (raw HID + USB audio).
/// Adaptive triggers, rumble, touchpad, and PS5-style audio haptics (clips played on the actuators).
///
/// Setup: add dualsense.dll to Included Files, add this script, then:
///   Create: dualsense_init();
///   Step:   dualsense_update();      // once per frame, before you read the touchpad
///   Clean-up / Game End: dualsense_shutdown();
/// Everything is a safe no-op when the DLL or the pad is missing.
///
/// Vibration modes (firmware): over USB the pad is switched to AUDIO haptics — clips and dualsense_rumble()
/// are rendered on the two voice-coil actuators through the pad's audio endpoint (like PS5). Over Bluetooth
/// there is no audio endpoint, so dualsense_rumble() drives the classic motor emulation and clips are unavailable.

enum DS_SIDE { L = 0, R = 1 }
enum DS_TRIGGER { OFF = 0, FEEDBACK = 1, WEAPON = 2, VIBRATION = 3 }

/// Load the DLL. Returns true when dualsense.dll was found (not whether a pad is connected).
function dualsense_init() {
	global.__ds = { ok: false, f: undefined, haptic: false, bt: false, next_try: 0,
		touch_was: false, touch_px: 0, touch_py: 0, touch_dx: 0, touch_dy: 0 };
	if (os_type != os_windows || !file_exists("dualsense.dll")) return false;
	var d = "dualsense.dll";
	global.__ds.f = {
		open:      external_define(d, "ds_open",             dll_cdecl, ty_real, 0),
		connected: external_define(d, "ds_connected",        dll_cdecl, ty_real, 0),
		bt:        external_define(d, "ds_is_bluetooth",     dll_cdecl, ty_real, 0),
		trigger:   external_define(d, "ds_trigger",          dll_cdecl, ty_real, 5, ty_real, ty_real, ty_real, ty_real, ty_real),
		rumble:    external_define(d, "ds_rumble",           dll_cdecl, ty_real, 2, ty_real, ty_real),
		close:     external_define(d, "ds_close",            dll_cdecl, ty_real, 0),
		t_active:  external_define(d, "ds_touch_active",     dll_cdecl, ty_real, 0),
		t_x:       external_define(d, "ds_touch_x",          dll_cdecl, ty_real, 0),
		t_y:       external_define(d, "ds_touch_y",          dll_cdecl, ty_real, 0),
		h_open:    external_define(d, "ds_haptic_open",      dll_cdecl, ty_real, 0),
		h_alive:   external_define(d, "ds_haptic_available", dll_cdecl, ty_real, 0),
		h_play:    external_define(d, "ds_haptic_play",      dll_cdecl, ty_real, 3, ty_string, ty_real, ty_real),
		h_playing: external_define(d, "ds_haptic_playing",   dll_cdecl, ty_real, 1, ty_real),
		h_stop:    external_define(d, "ds_haptic_stop",      dll_cdecl, ty_real, 1, ty_real),
		h_stopall: external_define(d, "ds_haptic_stop_all",  dll_cdecl, ty_real, 0),
		h_master:  external_define(d, "ds_haptic_master",    dll_cdecl, ty_real, 1, ty_real),
		h_tone:    external_define(d, "ds_haptic_rumble_tone", dll_cdecl, ty_real, 2, ty_real, ty_real),
		h_close:   external_define(d, "ds_haptic_close",     dll_cdecl, ty_real, 0)
	};
	dualsense_update();
	return true;
}

/// Call once per frame: reconnects the pad (every 2 s while absent), keeps the audio endpoint alive, reads the touchpad.
function dualsense_update() {
	var s = global.__ds; if (s.f == undefined) return;
	var f = s.f;
	if (s.ok) {
		if (external_call(f.connected) < 0.5) {
			s.ok = false; s.haptic = false; external_call(f.h_close);
		} else if (s.haptic && external_call(f.h_alive) < 0.5) {
			s.haptic = false; external_call(f.h_close);          // endpoint gone -> classic motors
		} else if (!s.haptic && !s.bt && current_time >= s.next_try) {
			s.next_try = current_time + 2000;                     // USB but no endpoint yet: retry
			s.haptic = external_call(f.h_open) > 0.5;
		}
	} else if (current_time >= s.next_try) {
		s.next_try = current_time + 2000;
		if (external_call(f.open) > 0.5) {
			s.ok = true; s.bt = external_call(f.bt) > 0.5;
			s.haptic = !s.bt && external_call(f.h_open) > 0.5;
		}
	}
	// touchpad delta (pad units, 1920x1080)
	s.touch_dx = 0; s.touch_dy = 0;
	if (!s.ok) { s.touch_was = false; return; }
	var on = external_call(f.t_active) > 0.5;
	if (on) {
		var tx = external_call(f.t_x), ty = external_call(f.t_y);
		if (s.touch_was) { s.touch_dx = tx - s.touch_px; s.touch_dy = ty - s.touch_py; }
		s.touch_px = tx; s.touch_py = ty;
	}
	s.touch_was = on;
}

/// True while a DualSense / DualSense Edge is open.
function dualsense_connected() { return global.__ds.ok; }
/// True when the open pad is on Bluetooth (no audio haptics, classic motors only).
function dualsense_is_bluetooth() { return global.__ds.ok && global.__ds.bt; }
/// True when clips can be played on the actuators (USB, audio endpoint open).
function dualsense_haptics_available() { return global.__ds.ok && global.__ds.haptic; }

/// Adaptive trigger. side: DS_SIDE.L/R. mode: DS_TRIGGER.OFF | FEEDBACK(position 0-9, strength 0-8) |
/// WEAPON(start 2-7, end start+1..8, strength 0-8) | VIBRATION(position 0-9, amplitude 0-8, frequency Hz).
/// Same semantics as the PS5 ps5_gamepad_set_trigger_effect_* functions. Returns true when the report was sent.
function dualsense_trigger(_side, _mode, _a = 0, _b = 0, _c = 0) {
	var s = global.__ds; if (!s.ok) return false;
	if (external_call(s.f.trigger, _side, _mode, _a, _b, _c) < 0.5) { s.ok = false; s.haptic = false; external_call(s.f.h_close); return false; }
	return true;
}

/// Rumble 0..1 per side (left = low-frequency "big" motor, right = "small" motor). On USB this is rendered
/// as tones on the actuators (see dualsense_rumble_tone); on Bluetooth on the classic motors.
function dualsense_rumble(_left, _right) {
	var s = global.__ds; if (!s.ok) return false;
	if (external_call(s.f.rumble, clamp(_left, 0, 1), clamp(_right, 0, 1)) < 0.5) { s.ok = false; s.haptic = false; external_call(s.f.h_close); return false; }
	return true;
}

/// Tone frequencies used to render dualsense_rumble() in audio mode (default 70 Hz left, 140 Hz right).
function dualsense_rumble_tone(_hz_left, _hz_right) {
	var s = global.__ds; if (s.f == undefined) return;
	external_call(s.f.h_tone, _hz_left, _hz_right);
}

/// Play a haptic clip (16-bit PCM WAV, mono or stereo — first channel; any sample rate) on both actuators.
/// `_path` = full path (e.g. working_directory + "clip.wav"). Returns a voice id 0..3 or -1.
function dualsense_clip_play(_path, _loop = false, _gain = 1) {
	if (!dualsense_haptics_available()) return -1;
	return external_call(global.__ds.f.h_play, _path, _loop ? 1 : 0, _gain);
}
function dualsense_clip_playing(_id) { return dualsense_haptics_available() && external_call(global.__ds.f.h_playing, _id) > 0.5; }
function dualsense_clip_stop(_id)    { if (global.__ds.f != undefined) external_call(global.__ds.f.h_stop, _id); }
function dualsense_clip_stop_all()   { if (global.__ds.f != undefined) external_call(global.__ds.f.h_stopall); }
/// Master gain for all clips, 0..1 (e.g. a vibration-strength setting).
function dualsense_clip_master(_gain) { if (global.__ds.f != undefined) external_call(global.__ds.f.h_master, clamp(_gain, 0, 1)); }

/// Touchpad: one finger, pad units 0..1919 x 0..1079; dx/dy = movement since the previous frame.
function dualsense_touch_active() { return global.__ds.ok && global.__ds.touch_was; }
function dualsense_touch_x()  { return global.__ds.touch_px; }
function dualsense_touch_y()  { return global.__ds.touch_py; }
function dualsense_touch_dx() { return global.__ds.touch_dx; }
function dualsense_touch_dy() { return global.__ds.touch_dy; }

/// Release the pad (restores classic mode, stops everything).
function dualsense_shutdown() {
	var s = global.__ds; if (s.f == undefined) return;
	if (s.ok) { external_call(s.f.rumble, 0, 0); external_call(s.f.trigger, 0, 0, 0, 0, 0); external_call(s.f.trigger, 1, 0, 0, 0, 0); }
	external_call(s.f.h_close);
	if (s.ok) external_call(s.f.close);
	s.ok = false; s.haptic = false;
}
