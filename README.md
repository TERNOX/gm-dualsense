# gm-dualsense

DualSense (PS5 controller) features for **GameMaker** games on **Windows**, without Steam, SDL or any
Sony library:

| Feature | USB | Bluetooth |
|---|---|---|
| Adaptive triggers — feedback / weapon / vibration (same modes as the PS5 `ps5_gamepad_set_trigger_effect_*` functions) | ✅ | ✅ |
| Rumble (left / right, 0..1) | ✅ (rendered on the actuators) | ✅ (classic motors) |
| **Audio haptics** — play a WAV clip on the actuators, exactly like PS5 "advanced vibration" | ✅ | ❌ (the pad has no audio endpoint over BT) |
| Touchpad — one finger, position + per-frame delta | ✅ | ✅ |
| DualSense Edge | ✅ | ✅ |

Works alongside GameMaker's own `gamepad_*` input: the DLL only *writes* to the pad (HID output reports)
and reads the touchpad; buttons/sticks keep coming through `gamepad_button_check` etc.

## Quick start

1. Copy `bin/dualsense.dll` into your project's **Included Files** (`datafiles/`).
2. Add `gml/dualsense.gml` as a script.
3. In a persistent controller object:
   ```gml
   // Create
   dualsense_init();
   // Step (once per frame)
   dualsense_update();
   // Clean Up / Game End
   dualsense_shutdown();
   ```
4. Use it:
   ```gml
   dualsense_trigger(DS_SIDE.R, DS_TRIGGER.FEEDBACK, 4, 8);          // stiff R2 from mid-travel
   dualsense_trigger(DS_SIDE.L, DS_TRIGGER.WEAPON, 3, 6, 8);         // click between positions 3 and 6
   dualsense_trigger(DS_SIDE.R, DS_TRIGGER.VIBRATION, 2, 6, 30);     // buzz at 30 Hz from position 2
   dualsense_trigger(DS_SIDE.R, DS_TRIGGER.OFF);

   dualsense_rumble(0.6, 0.3);                                        // left / right, 0..1
   var v = dualsense_clip_play(working_directory + "hit_v.wav");     // haptic clip (USB)
   var loop = dualsense_clip_play(working_directory + "engine_v.wav", true, 0.8);
   dualsense_clip_stop(loop);   dualsense_clip_master(0.5);           // master gain 0..1

   if (dualsense_touch_active()) rub += abs(dualsense_touch_dx());    // touchpad swipe
   ```

A complete, compilable example project is in `example/DualSenseDemo` (open it in the IDE, plug the pad in
by USB, run): Cross = rumble, Circle = clip, Square = looping clip with L2 as gain, triggers always on,
touchpad read-out on screen. `example/o_dualsense_demo.gml` is the same code as plain text.

Everything is a no-op when the DLL or the pad is absent, so the same build runs fine with Xbox pads or
no pad at all. Steam users: if Steam's **PlayStation Configuration Support** is on, Steam owns the pad and
this DLL can't open it — either ask players to turn it off for your game, or use Steam Input for
PlayStation pads and this DLL only as the non-Steam fallback.

## API

| Function | Notes |
|---|---|
| `dualsense_init()` | loads the DLL; `true` when found |
| `dualsense_update()` | per frame: reconnect every 2 s, audio-endpoint retry, touchpad delta |
| `dualsense_connected()` / `dualsense_is_bluetooth()` / `dualsense_haptics_available()` | state |
| `dualsense_trigger(side, mode, a, b, c)` | `DS_SIDE.L/R`; `DS_TRIGGER.OFF`, `FEEDBACK(position 0-9, strength 0-8)`, `WEAPON(start 2-7, end start+1..8, strength 0-8)`, `VIBRATION(position 0-9, amplitude 0-8, frequency Hz)` |
| `dualsense_rumble(left, right)` | 0..1; sent only when it changes is up to you (cheap anyway) |
| `dualsense_rumble_tone(hz_left, hz_right)` | tones used for rumble in audio mode (default 70 / 140 Hz) |
| `dualsense_clip_play(path, loop = false, gain = 1)` | 16-bit PCM WAV, mono/stereo (first channel), any rate; returns voice id 0..3 or -1; 4 voices, one-shots get stolen first |
| `dualsense_clip_playing(id)` / `dualsense_clip_stop(id)` / `dualsense_clip_stop_all()` / `dualsense_clip_master(gain)` | |
| `dualsense_touch_active()` / `_x()` / `_y()` / `_dx()` / `_dy()` | pad units 1920×1080 |
| `dualsense_shutdown()` | releases the pad, restores classic mode |

Raw DLL exports (`ds_*`) are documented at the top of `src/dualsense.cpp` and `src/dualsense_haptic.cpp`
if you'd rather call them directly.

## Making haptic clips

On PS5 the "advanced vibration" is just audio played into the controller; the same works here. Take the
`_v` clips from your PS5 build, or author new ones: low-frequency content (40–250 Hz) is what you feel,
transients give texture. Export as mono 16-bit WAV, e.g. with ffmpeg:

```
ffmpeg -i hit.ogg -ac 1 -ar 48000 -sample_fmt s16 hit_v.wav
```

Clips go on both actuators; use `dualsense_rumble(l, r)` for left/right-only feel.

## How it works / why the rear channels looked "dead" in other projects

A DualSense on USB shows up in Windows as a 4-channel audio device: front pair = speaker, rear pair =
left / right actuator. The firmware has **two mutually exclusive vibration modes** chosen by the HID output
report: a report with `valid_flag0 & 0x03` (+ `valid_flag2 & 0x04` on newer firmware — "classic rumble style
haptics" in the Linux driver) switches to motor emulation and **mutes the audio path**; a report without
those bits switches back to audio haptics (the motor bytes are then ignored). Most community code sets those
bits on every report, which is why WASAPI experiments fail. This DLL keeps the classic bits off while the
audio endpoint is open (USB) and renders rumble as tones there; over Bluetooth it uses the classic bits.

Audio goes through plain WASAPI (shared mode when the endpoint mix format has 4 channels, exclusive
otherwise), 48 kHz, `KSAUDIO_SPEAKER_QUAD`. Reports: USB report `0x02`, BT report `0x31` with CRC-32 over
`0xA2` + payload; output length from the device's HID caps.

## Building the DLL

Visual Studio 2022 (any edition) with the C++ desktop workload: run `src\build.cmd` → `bin\dualsense.dll`
(x64, no dependencies beyond Windows). The DLL is also committed prebuilt.

Test without GameMaker: `.\tools\test.ps1` (triggers, rumble, clip, touchpad).

## Legal

Clean-room implementation from the publicly documented HID report layout (as used by the Linux kernel
`hid-playstation` driver, SDL, DS4Windows, Steam). No Sony SDK, headers, libraries or code are used or
required; it only talks to hardware the player owns through public Windows APIs (HID, WASAPI). "DualSense"
and "PlayStation" are trademarks of Sony Interactive Entertainment, used descriptively — this project is not
affiliated with or endorsed by Sony. Don't use PlayStation logos or claim official support in your store page
on the basis of this library.

MIT license.
