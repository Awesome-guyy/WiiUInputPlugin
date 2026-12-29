# WiiU Input Plugin
![Project Logo](WiiUInputPluginLogo.png)

This plugin allows you to use certain controllers (like a Classic Controller or a GameCube controller) as another one, like a Sideways Wii Remote. Other controller support is planned for the future.

It is still being worked on and may have bugs.

# Installation
1. Copy `WiiUInputPlugin.wps` to `sd:/wiiu/environments/aroma/plugins/`.
2. Optional, for custom button layouts: copy the `Layouts` folder into a folder named `WiiUInputPlugin` at the root of your SD card, so you get `sd:/WiiUInputPlugin/Layouts/Example.ini`.

Open the Aroma plugin settings (L + D-pad Down + Minus on the GamePad) to choose what each controller acts as.

# Default buttons
| Classic Controller | Sideways Remote | Pro Controller |
|---|---|---|
| D-pad | D-pad | D-pad |
| Left stick | D-pad | Left stick |
| Right stick | - | Right stick |
| A / B | 2 / 1 | A / B |
| X / Y | A / B | X / Y |
| L / R / ZL / ZR | - | L / R / ZL / ZR |

| Wii Remote + Nunchuk | Sideways Remote | Pro Controller |
|---|---|---|
| Nunchuk stick | D-pad | Left stick |
| D-pad | - | D-pad |
| A / B | 2 / 1 | A / B |
| 1 / 2 | - | X / Y |
| C / Z | A / B | L / ZL |

| GamePad | Sideways Remote | Pro Controller | Classic Controller |
|---|---|---|---|
| D-pad | D-pad | D-pad | D-pad |
| Left stick | D-pad | Left stick | Left stick |
| Right stick | - | Right stick | Right stick |
| A / B | 2 / 1 | A / B | A / B |
| X / Y | A / B | X / Y | X / Y |
| L / R / ZL / ZR | - | L / R / ZL / ZR | L / R / ZL / ZR |
| Stick clicks | - | Stick clicks | - |

| GameCube controller | Sideways Remote | Pro Controller |
|---|---|---|
| D-pad | D-pad | D-pad |
| Left stick | D-pad | Left stick |
| C-stick | - | Right stick |
| A / B | 2 / 1 | A / B |
| X / Y | A / B | X / Y |
| L | - | ZL |
| R | Shake | ZR |
| Z | - | R |
| Start | Plus | Plus |
| Z + Start | Minus | Minus |

Plus, Minus and HOME stay the same on the other controllers.

Pro Controller mode also works in games that normally disconnect Wii Remotes, like The Wind Waker HD. If a controller doesn't work in a game, open the plugin settings while still in the game and add `sd:/WiiUInputPlugin/controller-log.txt` to your bug report.

# Using the GamePad as another controller
Set **GamePad as** in the plugin settings. It is off by default.

- The game stops seeing the GamePad as a GamePad, including its touch screen. To get it back, open the plugin settings and set **GamePad as** to None.
- **GamePad controller slot** is the controller number the GamePad takes over. A real controller in that slot is ignored, so pick the first free one. For example, with 2 other controllers connected, use slot 3.
- It only works in games, not in the Wii U Menu. Pro Controller mode only works in games that support the Pro Controller.
- As a Sideways Remote, tilting the GamePad works like tilting the remote (experimental).
- Don't use the original gamepadtopro plugin at the same time.

# Using a Wii Balance Board (debug)
Set **Balance Board** to Gyro in the plugin settings. Turn the board on and leave it empty for a second, so that the plugin can measure it. Then step on it, stand still for a second and lean: left and right turn, forward and back look down and up. If a direction is the wrong way round, change **Balance Board direction**. **Balance Board strength** changes how far a lean goes.

**Balance Board style** is one of these:
- **Lean more = faster**: leaning further turns faster, and looks further up or down. Standing straight levels the view.
- **Smooth**: leaning in any direction moves the view that way at the same speed. The view stays where it is when you stand straight. To level it, step off and on again.

This is a test version. It saves `sd:/WiiUInputPlugin/board-log.txt` when you open the plugin settings in a game. **That file contains your weight.**

# Using GameCube controllers (experimental)
You need a GameCube controller adapter for the Wii U. If it has a switch, set it to Wii U mode. Set **GameCube controllers as** in the plugin settings, it is off by default.

- **The port is the controller number**: port 1 is Player 1's controller and so on. Use a port whose number no other controller has. If a slot is taken, the other controller keeps it.
- Only the adapter's black USB plug is needed. For rumble, plug in the grey one too.
- There is no HOME button yet. Use the one on the GamePad.
- Don't touch the sticks while plugging in the controller, that position becomes the middle.
- It only works in games, not in the Wii U Menu. Pro Controller mode only works in games that support the Pro Controller.
- In Super Smash Bros. the plugin leaves the adapter alone, as the game supports it by itself.
- If it doesn't work in a game, press a few buttons, open the plugin settings while still in the game and add `sd:/WiiUInputPlugin/gc-adapter-log.txt` to your bug report.

# Using another controller as the GamePad (very experimental)
Set **Pro Controller as** or **Wii Remote + Nunchuk as** to **GamePad (experimental)**. This is new and only tested in Splatoon so far, where buttons, sticks and gyro work. It may not work at all in other games.

- Keep the real GamePad turned on. It keeps working at the same time, so you can still use its touch screen.
- Only the first matching controller is used, and it stops controlling anything else in the game.
- A Wii Remote needs MotionPlus (built into the Wii Remote Plus) for gyro. Without it, only the buttons and stick work.
- The gyro turns on by itself. Keep the remote still for a few seconds at the start and point it at the TV like normal. If it does not turn on, unplug the Nunchuk in the game and plug it back in.
- In games that don't use other controllers themselves, it takes about 5 seconds to start working.
- There is no rumble, and no right stick on the Wii Remote + Nunchuk.
- The Wii Remote + Nunchuk uses the same buttons as in Pro Controller mode by default. `Layouts/Splatoon.ini` has buttons made for Splatoon.

## Gyro log
The top line of the plugin settings shows whether a controller is connected and whether its gyro works. If the gyro doesn't work in a game:

1. Play for about 15 seconds with the Wii Remote + Nunchuk connected.
2. Open the plugin settings while still in the game. This saves `sd:/WiiUInputPlugin/gyro-log.txt` (only if a Wii Remote was used as the GamePad).
3. Add that file to your bug report. It lists what happened while the gyro was starting and the ID of the game, nothing personal.

The file is replaced each time.

# Custom button layouts
Layouts are `.ini` text files in `sd:/WiiUInputPlugin/Layouts/`. Copy [`Example.ini`](Layouts/Example.ini), which lists every button, then choose your file under **Button layout** in the plugin settings.

```ini
[classic_sideways]
A = 2
ZR = SHAKE
```

- Buttons you leave out keep their default.
- The file is loaded when a game starts and when you close the plugin settings, so you can edit it without rebooting.
- Lines with mistakes are skipped. The next time you open the plugin settings, they show how many there were.
- Sections are named `[controller_mode]`, for example `[gamepad_pro]` or `[nunchuk_sideways]`.
- GameCube sections are `[gamecube_sideways]` and `[gamecube_pro]`.
- `SHAKE` works in the Sideways Remote modes only. It is experimental and may not work in every game.

# Building
GitHub builds the plugin on every push. Open the **Actions** tab, pick the newest run and download **WiiUInputPlugin** at the bottom of the page. When a new version number reaches `main`, it is also published as a release.

Building needs wut 1.9.2 or newer. To build it yourself with Docker, which includes everything:
```bash
docker build -t wiiuinputplugin-builder - < Dockerfile
docker run --rm -v "$PWD:/project" wiiuinputplugin-builder make
```

# AI Usage
This project was made almost entirely with AI usage. However, I do test on real hardware for each update.

# Credits
awesome - Main owner/creator of the plugin.

capitalistspz - Creator of gamepadtopro, this plugin based on their plugin. https://github.com/capitalistspz/gamepadtopro

Maschell and the wiiu-env contributors - Creators of the Wii U Plugin System (WUPS), the library this plugin is built with. https://github.com/wiiu-env/WiiUPluginSystem

# License
This plugin is under the [MIT License](LICENSE).

The compiled `.wps` also contains parts of WUPS, which is under the [GNU LGPL v3](licenses/WUPS-LGPL-3.0.txt) (an addition to the [GNU GPL v3](licenses/GPL-3.0.txt)). To use a different version of WUPS, change it in the `Dockerfile` and build the plugin again.
