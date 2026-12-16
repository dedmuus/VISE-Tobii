<p align="center">
  <img src="docs/images/banner.svg" alt="VISE Tobii: look around in GTA VI first person with your eyes and head" width="100%">
</p>

<p align="center">
  <a href="../../releases/latest"><b>⬇️ Download</b></a> &nbsp;·&nbsp;
  <a href="#-install"><b>📦 Install</b></a> &nbsp;·&nbsp;
  <a href="#-settings"><b>⚙️ Settings</b></a> &nbsp;·&nbsp;
  <a href="#-problems"><b>🛠️ Problems</b></a>
</p>

<br>

## 👀 What is this?

A mod for **GTA VI** on PC.

It lets you **look around in first person** with a **Tobii eye tracker**.

- Turn your **head** a little. The camera turns further.
- Look toward the **edge of the screen**. The view follows.
- Look back at the **middle**. The view comes back.

It feels like the Tobii look in **Star Citizen**.

Your mouse and controller still work as normal.

> [!NOTE]
> This is a **test version**. It has passed offline tests, but it is new. Please tell us how it feels.

<br>

## 🧠 How it works

<p align="center">
  <img src="docs/images/how-it-works.svg" alt="1. The tracker reads your eyes and head. 2. This mod smooths and blends them. 3. The game camera turns." width="100%">
</p>

<p align="center">
  <img src="docs/images/look-mix.svg" alt="Head gives up to half the turn, eyes give up to half. Together up to 120 degrees each way. Look and turn the same way for a boost." width="100%">
</p>

### 🚗 In a car

- The game's car camera does not take a camera angle from mods.
- So in a car, the mod turns the view with **tiny mouse moves**, like you would.
- It learns the right mouse speed by itself in the first few seconds.
- Use the **stick** any time. Where you leave the view becomes the new middle.
- A PlayStation or Xbox controller is read directly, so the mod knows when you use the stick.

<br>

## 🎮 Works with

The mod runs on **VISE**, so it works with the runners that VISE supports.

| Runner | Status |
| :-- | :-- |
| [**VODKA**](https://github.com/skuza-oss/vodka) | ✅ **Tested in game** |
| **LarpCity** (and Larp / CNF-Larp) | 🟡 **Supported**, not tested in game yet |
| Other VISE runners | 🟡 Should work. See the [VISE runner list](https://github.com/letilav0/VISE#readme). |

> [!TIP]
> Tried it on a runner that is not marked as tested? [Tell us how it went](../../issues).

<br>

## ✅ What you need

| | What | Where to get it |
| :-: | :-- | :-- |
| 1 | **GTA VI** on PC (version 1.0.2.1) | — |
| 2 | **VISE** (the mod loader) | [VISE releases](https://github.com/letilav0/VISE/releases/latest) |
| 3 | **Tobii Eye Tracker 5** (or 4C) | [Tobii Eye Tracker 5](https://gaming.tobii.com/product/eye-tracker-5/) |
| 4 | **Tobii Experience** (the Tobii app) | [Tobii setup page](https://gaming.tobii.com/getstarted/) |
| 5 | **This mod** | [Latest release](../../releases/latest) |

> [!TIP]
> In **Tobii Experience**, run the **calibration** and turn **head tracking on**.

<br>

## 📦 Install

1. **Close** the game.
2. **Download** `tobii-first-person.asi` from the [latest release](../../releases/latest).
3. **Copy** it into your runner's **`plugins`** folder.
   This is the same folder as your other `.asi` mods.

   | Runner | Where the `plugins` folder is |
   | :-- | :-- |
   | **VODKA** | The `plugins` folder VISE uses for VODKA |
   | **LarpCity** | `Larp\bin\plugins` (next to `larp.exe`) |
   | **Other runners** | The `plugins` folder next to the runner `.exe` |

4. **Start** the game and load your save.
5. Turn on **First-Person View**:
   - **VODKA:** press **F7**.
   - **Other runners:** open the **VISE menu** and turn on **First-Person View**.
6. **Look** at the middle of the screen for one second.
   The mod learns where "straight ahead" is.

That's it. 🎉

<br>

## ⌨️ Keys

| Key | What it does |
| :-: | :-- |
| **F7** (VODKA) | Turn **First-Person View** on / off |
| **End** | Turn the mod **on / off** |
| **Home** | **Recentre** (look at the middle first) |

You can change the keys in the settings file.

<br>

## ⚙️ Settings

The settings file is made the first time you play:

```
plugins\tobii-first-person\tobii-first-person.ini
```

**To change a setting:**

1. Open the file in **Notepad**.
2. Change the number.
3. **Save**. It works straight away, no restart needed.

### The main ones

| Setting | Start value | What it does |
| :-- | :-: | :-- |
| `input_mix` | `0.5` | `1` = head only. `0` = eyes only. |
| `camera_boost` | `1.0` | Extra turn when you look and turn the same way. `0` = off. |
| `center_stabilization` | `0.4` | Bigger = calmer in the middle. |
| `auto_center` | `1` | Fixes "straight ahead" over time. `0` = off. |
| `max_yaw` | `120` | Biggest turn left / right (degrees). |
| `max_pitch` | `50` | Biggest turn up / down (degrees). |
| `eye_smoothing` | `0.20` | Lower = eyes feel quicker. |
| `resume_time` | `0.8` | Fade-in time after you turn with the stick or mouse. |
| `eye_settle_time` | `0.12` | Eyes must rest this long before the view follows. |
| `in_vehicles` | `1` | `0` = off while driving. |
| `vehicle_input_mix` | `0.8` | While driving: `1` = head only, `0` = eyes only. |
| `vehicle_smoothing` | `1.4` | How much smoother it is while driving. Higher = smoother. |
| `pause_while_aiming` | `1` | View goes back to centre when you aim. |

### More settings

| Setting | Start value | What it does |
| :-- | :-: | :-- |
| `look_style` | `starcitizen` | `classic` = head look, eyes only at the edges. |
| `head_range_yaw` | `25` | Lower = head is more sensitive. |
| `head_smoothing` | `0.07` | Higher = smoother, but slower. |
| `eye_tracking` | `1` | `0` = head only. |
| `invert_yaw` | `0` | `1` = flip left / right. |
| `invert_pitch` | `0` | `1` = flip up / down. |
| `activate` | `first_person` | `always` = also in third person. |
| `toggle_key` | `End` | Key for on / off. |
| `recenter_key` | `Home` | Key for recentre. |
| `vehicle_method` | `mouse` | How the view turns in cars. `camera` = old way. |

<br>

## 🔌 Where the tracking data comes from

**Tobii (normal way)**

- The mod uses the Tobii software on your PC.
- This project does **not** include any Tobii files.

**opentrack (backup)**

- [opentrack](https://github.com/opentrack/opentrack/releases) works too. It also works with webcams.
- In opentrack, set **Output** to **UDP over network**.
- Address: `127.0.0.1` · Port: `4242`

<br>

## 🛠️ Problems

First, open the log file:

```
plugins\tobii-first-person\tobii-first-person.log
```

| What you see | What to do |
| :-- | :-- |
| Log says **`not found`** | Install [opentrack](https://github.com/opentrack/opentrack/releases). It includes the Tobii file the mod needs. |
| Log says **`not in first person`**, but you are | Set `activate=always` |
| Camera acts up **in a car** | Drive for 20 seconds, then [send us the log](../../issues). It records a short camera trace each time you get in. You can also try `vehicle_method=camera` in the settings file. |
| Log says **`active`**, but the camera does not move | Set `camera_call=set`. Still nothing? Set `method=mouse`. |
| Camera turns the **wrong way** | Set `invert_yaw=1` (or `invert_pitch=1`) |
| Too **twitchy** | Raise `center_stabilization` or `eye_smoothing` |
| Too **slow** | Lower `head_range_yaw` |

**Reporting a problem?**

1. Set `debug_log_seconds=2` in the settings.
2. Play for one minute.
3. [Open an issue](../../issues) and attach the log file.

<br>

## 🔒 Privacy

- Eye and head data **stays on your PC**.
- Nothing is saved or sent anywhere.

<br>

## 🧰 For developers

<details>
<summary><b>Build it yourself</b></summary>

<br>

**Windows** (Visual Studio 2022):

```
git clone --branch v0.4.0 --depth 1 https://github.com/letilav0/VISE vise-sdk-src
cmake -S . -B build -A x64 -DVISE_ROOT=vise-sdk-src
cmake --build build --config Release
```

**Tests** (Linux or Windows):

```
cmake -S . -B build -DTFP_TESTS_ONLY=ON -DVISE_ROOT=vise-sdk-src
cmake --build build
build/tfp_tests
build/tfp_fake_host_test
```

`tfp_fake_host_test` runs the real mod against a fake game camera.

</details>

<details>
<summary><b>How the camera is moved</b></summary>

<br>

- A background thread reads the newest head pose and gaze point.
- Each game tick, the mod works out the wanted turn.
- It adds **only the change** since the last tick to the camera.
- So your own mouse or stick movement is never overwritten.
- When first person ends, or you pause or aim, the turn eases back to zero.

</details>

<br>

## 💜 Credits

- [VISE](https://github.com/letilav0/VISE) by letilav0 — the mod loader and SDK (MIT)
- [opentrack](https://github.com/opentrack/opentrack) — UDP head-tracking protocol
- Look style inspired by **Star Citizen**'s Tobii support

<br>

<sub>Tobii is a trademark of Tobii AB. Star Citizen is a trademark of Cloud Imperium Games. GTA VI is a trademark of Rockstar Games. This is an unofficial fan mod. It is not made or endorsed by any of them. Copyright (c) 2026 dedmuus. Released under the [GNU General Public License v3.0](LICENSE).</sub>
