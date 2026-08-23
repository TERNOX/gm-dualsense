draw_text(16, 16, "DualSense: " + (dualsense_connected() ? (dualsense_is_bluetooth() ? "Bluetooth" : "USB") : "not found"));
draw_text(16, 40, "audio haptics: " + string(dualsense_haptics_available()));
draw_text(16, 64, "touch: " + (dualsense_touch_active() ? string(dualsense_touch_x()) + "," + string(dualsense_touch_y()) : "-") + "  swipe " + string(swipe));
draw_text(16, 88, "Cross = rumble   Circle = clip   Square (hold) = loop, L2 = gain   triggers always on");
