dualsense_update();
if (!dualsense_connected()) exit;

// 1) Adaptive triggers: R2 = stiff resistance from mid-travel, L2 = "weapon" click between 3 and 6
dualsense_trigger(DS_SIDE.R, DS_TRIGGER.FEEDBACK, 4, 8);
dualsense_trigger(DS_SIDE.L, DS_TRIGGER.WEAPON, 3, 6, 8);

// 2) Rumble while Cross (gamepad_button_check works in parallel with the DLL — it only *writes* to the pad)
var pad = 0;   // whichever slot your pad got; see gamepad_get_description()
var held = gamepad_button_check(pad, gp_face1);
dualsense_rumble(held ? 0.6 : 0, held ? 0.3 : 0);

// 3) One-shot haptic clip on Circle press (USB only)
if (gamepad_button_check_pressed(pad, gp_face2))
	dualsense_clip_play(working_directory + "demo_thud.wav", false, 1);

// 4) Looping clip while Square is held, gain follows L2 pull
if (gamepad_button_check(pad, gp_face3)) {
	if (clip_loop < 0 || !dualsense_clip_playing(clip_loop))
		clip_loop = dualsense_clip_play(working_directory + "demo_thud.wav", true, 1);
	dualsense_clip_master(0.3 + 0.7 * gamepad_button_value(pad, gp_shoulderlb));
} else if (clip_loop >= 0) {
	dualsense_clip_stop(clip_loop); clip_loop = -1; dualsense_clip_master(1);
}

// 5) Touchpad: swipe speed
swipe = dualsense_touch_active() ? point_distance(0, 0, dualsense_touch_dx(), dualsense_touch_dy()) : 0;
