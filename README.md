# WiiU Input Plugin
![Project Logo](WiiUInputPluginLogo.png)

This plugin allows you to use certain controllers (like a Classic Controller) as another one, like a Sideways Wii Remote. Other controller support is planned for the future.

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

Plus, Minus and HOME stay the same everywhere.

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
- `SHAKE` works in the Sideways Remote modes only. It is experimental and may not work in every game.

# AI Usage
This project was made almost entirely with AI usage. However, I do test on real hardware for each update.

# Credits
awesome - Main owner/creator of the plugin.

capitalistspz - Creator of gamepadtopro, this plugin based on their plugin. https://github.com/capitalistspz/gamepadtopro

# MIT License
