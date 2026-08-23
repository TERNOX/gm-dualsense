// Example object — paste each section into the matching event of an object placed in your first room.
// Needs: dualsense.dll and demo_thud.wav in Included Files, the dualsense.gml script in the project.

// ===== Create =====
dualsense_init();
clip_loop = -1;          // voice id of a looping clip
tension = 0;             // 0..1 demo value driven by L2

// ===== Step =====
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

// ===== Draw =====
draw_text(16, 16, "DualSense: " + (dualsense_connected() ? (dualsense_is_bluetooth() ? "Bluetooth" : "USB") : "not found"));
draw_text(16, 40, "audio haptics: " + string(dualsense_haptics_available()));
draw_text(16, 64, "touch: " + (dualsense_touch_active() ? string(dualsense_touch_x()) + "," + string(dualsense_touch_y()) : "-") + "  swipe " + string(swipe));
draw_text(16, 88, "Cross = rumble   Circle = clip   Square (hold) = loop, L2 = gain   triggers always on");

// ===== Clean Up (or Game End) =====
dualsense_shutdown();
