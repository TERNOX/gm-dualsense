# Exercises bin\dualsense.dll against a connected DualSense without GameMaker:
# triggers (5 s), rumble left/right, then a haptic clip (USB only). Run from anywhere: .\tools\test.ps1
$root = Split-Path $PSScriptRoot -Parent
$dll = (Join-Path $root "bin/dualsense.dll").Replace("\", "/")
$src = @"
using System; using System.Runtime.InteropServices;
public static class DS {
 [DllImport("$dll", CallingConvention=CallingConvention.Cdecl)] public static extern double ds_open();
 [DllImport("$dll", CallingConvention=CallingConvention.Cdecl)] public static extern double ds_is_bluetooth();
 [DllImport("$dll", CallingConvention=CallingConvention.Cdecl)] public static extern double ds_trigger(double s, double m, double a, double b, double c);
 [DllImport("$dll", CallingConvention=CallingConvention.Cdecl)] public static extern double ds_rumble(double l, double r);
 [DllImport("$dll", CallingConvention=CallingConvention.Cdecl)] public static extern double ds_touch_active();
 [DllImport("$dll", CallingConvention=CallingConvention.Cdecl)] public static extern double ds_close();
 [DllImport("$dll", CallingConvention=CallingConvention.Cdecl)] public static extern double ds_haptic_open();
 [DllImport("$dll", CallingConvention=CallingConvention.Cdecl)] public static extern double ds_haptic_play(string p, double loop, double gain);
 [DllImport("$dll", CallingConvention=CallingConvention.Cdecl)] public static extern double ds_haptic_close();
}
"@
Add-Type -TypeDefinition $src
if ([DS]::ds_open() -lt 0.5) { "no DualSense found (USB or Bluetooth)"; exit 1 }
$bt = [DS]::ds_is_bluetooth() -gt 0.5
"pad: " + $(if ($bt) { "Bluetooth" } else { "USB" })
$audio = (-not $bt) -and ([DS]::ds_haptic_open() -gt 0.5)
"audio haptics: $audio"
"triggers: R2 feedback(4,8), L2 weapon(3,6,8) for 5 s — pull them"
[DS]::ds_trigger(1, 1, 4, 8, 0) | Out-Null; [DS]::ds_trigger(0, 2, 3, 6, 8) | Out-Null; Start-Sleep 5
[DS]::ds_trigger(0, 0, 0, 0, 0) | Out-Null; [DS]::ds_trigger(1, 0, 0, 0, 0) | Out-Null
"rumble left 1.5 s"; [DS]::ds_rumble(0.7, 0) | Out-Null; Start-Sleep -Milliseconds 1500
"rumble right 1.5 s"; [DS]::ds_rumble(0, 0.7) | Out-Null; Start-Sleep -Milliseconds 1500
[DS]::ds_rumble(0, 0) | Out-Null
if ($audio) { "clip demo_thud.wav"; [DS]::ds_haptic_play((Join-Path $root "example/demo_thud.wav"), 0, 1.0) | Out-Null; Start-Sleep 1 }
"touchpad finger down: " + [DS]::ds_touch_active()
[DS]::ds_haptic_close() | Out-Null; [DS]::ds_close() | Out-Null; "done"
