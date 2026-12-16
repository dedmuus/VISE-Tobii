# Tobii First Person for VISE

Look around in GTA VI's first-person view with a **Tobii eye tracker** (Eye Tracker 5 or 4C).
The default look style works like Star Citizen's Tobii look: your head and your eyes are blended
(half each by default), looking toward the edge in the same direction you turn your head boosts the turn,
small movements in the middle are ignored, and "straight ahead" slowly re-learns itself.
Look back at the middle and the view comes back.

It works with the **First-Person View** in the [VISE](https://github.com/letilav0/VISE) menu,
both the native mode and the "Scripted Eye Cam" mode. Your mouse or controller still works as normal;
the head movement is added on top.

> **Status: test version (0.2.0).** It has passed offline tests but has not been tried in the game yet.

## What you need

- GTA VI 1.0.2.1 on PC with a VISE runner (tested against VISE's 0.4.0 interface, so 0.4.0 or newer)
- A Tobii Eye Tracker 5 (or 4C with the Tobii Experience driver)
- **Tobii Experience** installed and running, and the tracker set up in it (calibrated, head tracking on)

## Install

1. Download `tobii-first-person.asi` from the [latest release](../../releases/latest).
2. Close the game.
3. Copy `tobii-first-person.asi` into your runner's `plugins` folder (the same folder as your other `.asi` mods).
4. Start the game, load your save, open the VISE menu and turn on **First-Person View**.
5. Sit normally and look at the middle of the screen for a second. The mod sets "straight ahead" automatically.

First run creates `plugins\tobii-first-person\tobii-first-person.ini` (settings) and `tobii-first-person.log`.

## Keys

| Key | What it does |
| --- | --- |
| **End** | Turn the look-around on or off |
| **Home** | Recentre: press it while looking at the middle of the screen |

You can change both in the settings file.

## Settings

Open `plugins\tobii-first-person\tobii-first-person.ini` in Notepad, change a value, save, and restart the game.
The most useful ones:

| Setting | Default | What it does |
| --- | --- | --- |
| `look_style` | starcitizen | `classic` = head look, eyes only nudge at the screen edges |
| `input_mix` | 0.5 | Like Star Citizen's Input Mix: 1 = head only, 0 = eyes only |
| `camera_boost` | 1.0 | Extra head sensitivity when eyes and head go the same way (0 = off) |
| `center_stabilization` | 0.4 | Bigger steady zone in the middle (0..1) |
| `auto_center` | 1 | Slowly re-learns where straight ahead is |
| `max_yaw` | 120 | How far (degrees) the camera can turn left/right |
| `head_range_yaw` | 25 | How far you turn your head for that full turn. Lower = more sensitive |
| `max_pitch` / `head_range_pitch` | 50 / 15 | The same for up/down |
| `curve` | 1.4 | Higher = calmer near the middle, faster near the edge |
| `eye_tracking` | 1 | 0 = head only |
| `eye_smoothing` | 0.20 | Like Gaze Responsiveness: lower = more responsive |
| `head_smoothing` | 0.07 | Higher = smoother but slower |
| `in_vehicles` | 1 | 0 = off while driving |
| `pause_while_aiming` | 1 | View eases back to centre while you aim |
| `activate` | first_person | `always` = also in third person |
| `invert_yaw` / `invert_pitch` | 0 | Set to 1 if the camera turns the wrong way |

## Where the head data comes from

- **Tobii (default):** the mod loads `tobii_stream_engine.dll` from your PC. It looks in the Tobii and opentrack
  program folders and next to the `.asi`. This project does not include any Tobii files.
- **opentrack (backup):** if you use [opentrack](https://github.com/opentrack/opentrack) (for Tobii or a webcam), set its
  output to **UDP over network**, address `127.0.0.1`, port `4242`. The mod listens there automatically.

## Problems?

| Problem | Try this |
| --- | --- |
| Nothing happens | Open `tobii-first-person.log`. If it says `tobii_stream_engine.dll not found`, install opentrack (it includes that file) or use opentrack's UDP output as above. |
| Log says `idle: not in first person` while you are in first person | Set `activate=always` |
| Camera does not move but the log says `active` | Set `camera_call=set`. If that does not help, set `method=mouse` |
| Camera turns the wrong way | Set `invert_yaw=1` (or `invert_pitch=1`) |
| Too twitchy | Raise `head_deadzone`, `head_smoothing`, or set `eye_tracking=0` |

To report a problem, set `debug_log_seconds=2`, play for a minute, and attach `tobii-first-person.log`.

## How it works

Each game tick the mod reads the newest head pose (and gaze point) on a background thread, shapes it with a
deadzone and curve, smooths it, and adds only the change since last tick to the gameplay camera's relative
heading and pitch. Because it only adds changes, your own mouse/stick movement is never overwritten, and the
offset is removed again when first person ends, the game pauses, you aim, or tracking is lost.

## Build

Windows (Visual Studio 2022):

```
git clone --branch v0.4.0 --depth 1 https://github.com/letilav0/VISE vise-sdk-src
cmake -S . -B build -A x64 -DVISE_ROOT=vise-sdk-src
cmake --build build --config Release
```

Tests run on Linux too: `cmake -S . -B build -DTFP_TESTS_ONLY=ON -DVISE_ROOT=vise-sdk-src` then run
`tfp_tests` and `tfp_fake_host_test` (the real plugin against a fake VISE host and camera).

## Credits

- [VISE](https://github.com/letilav0/VISE) by letilav0 (MIT): the plugin runner and SDK
- Camera natives and first-person research from the VISE project and its credited sources
- [opentrack](https://github.com/opentrack/opentrack) for the UDP protocol and its Tobii input

Tobii is a trademark of Tobii AB. This is an unofficial fan mod and is not made or endorsed by Tobii or Rockstar Games.
Tobii's Stream Engine is used under Tobii's own terms for personal, interactive use: no eye-tracking data is stored or sent anywhere.
