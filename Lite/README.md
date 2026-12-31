# x360ce Lite

Changes the sensitivity of the right stick outside the game: one value for hip fire, another while the left trigger is
held (ADS). It can also pull the view down while you aim and fire, against recoil. Everything else on the controller
passes through unchanged, vibration and the Guide button included.

It is one small native program with one window. It reads your XInput controller up to 1000 times a second and feeds a
virtual Xbox 360 controller through the [ViGEmBus](https://github.com/nefarius/ViGEmBus) driver, which must be installed.

## Before you play online

Do not run this program with Call of Duty or any other online game that bans programs like it: see Activision's
[security policy](https://support.activision.com/articles/call-of-duty-security-and-enforcement-policy), which lists "input
mapping software" as unauthorized. Many online games treat recoil control in particular as cheating, so keep it for offline
games and those that allow it. x360ce Lite does nothing to hide itself, HidHide or its virtual controller.

## Use

1. Start `x360ce-lite.exe`. Keep `ViGEmClient.dll` beside it.
2. Set `Hip fire` and `ADS`, from 10 % to 200 %. 100 % leaves the stick exactly as it is.
3. Minimise the window to the notification area. It keeps working there; closing it unplugs the virtual controller.

With several controllers connected, press a button on the one to use.

- **Below 100 %** the stick turns more slowly, at the edge too. If the game then ignores the stick, the stick stays inside
  the game's dead zone: raise `Game dead zone` until it works again, or lower the dead zone in the game. If a full push at
  50 % does nothing, start with 50 %. `Game dead zone` changes nothing while the sensitivity is 100 %.
- **Above 100 %** the stick reaches full speed before its edge. The top speed itself does not rise: for that, raise the
  sensitivity in the game.

`Recoil control` pulls the right stick down while both triggers are held, from 0 % (off) to 60 % of the full turning speed:

- Start with 10 %, fire at a wall while aiming, and raise it until the view stays level. If the view sinks, lower it.
- The pull is steady and the same for every weapon, so weapons with more or less recoil need another value.
- If a low value does nothing, the pull stays inside the game's dead zone: set `Game dead zone` first.
- Your own stick movement is added to the pull. `ADS` does not change its strength.
- With inverted look (pushing the stick up looks down) the pull goes the wrong way: leave it at 0 %.

Settings are kept in `%APPDATA%\x360ce-lite\settings.ini`. `AdsOn` and `AdsOff` there, from 0 to 255, set how far the left
trigger is pulled when ADS starts and ends, and the right one when recoil control does. `AdsOff` must be the smaller one.

## Hiding the real controller

The game sees two controllers: the real one and the virtual one. If it reads the real one, nothing changes; if it reads
both, they fight each other. With the [HidHide](https://github.com/nefarius/HidHide) driver installed, x360ce Lite hides
the real one from every other program:

- Connect the controller and start x360ce Lite **before** the game. A game that is already running keeps the controller it
  has opened.
- If a game finds no controller, it may listen to the first one only, and the hidden one still holds that place. Unplug the
  controller, start x360ce Lite, plug the controller in again, and then start the game.
- The window says whether hiding is on. Clear `Hide the real controller from games` to do without.
- Switching off or closing x360ce Lite shows the controller again. If it was ended by force, the next start does that.
- It takes out of HidHide's lists only what it added itself. Where HidHide's other settings stand in the way, it changes
  nothing and says so.

To show the controller by hand, close x360ce Lite and run `x360ce-lite.exe --show`. Or open HidHide Configuration Client,
clear `Enable device hiding`, or untick the controller under `Devices`. If a game still does not find the controller
afterwards, unplug it and plug it in again.

[Help.HidHide](../docs/Help.HidHide.md) names a problem HidHide causes on some computers.

## Build

Run `build.cmd`. It needs only the C++ tools of Visual Studio 2022 or later, and writes the program to `build`. It also runs
`sens_tests.exe`. `build\lite_e2e.exe --run` tests the whole program with a second virtual controller in place of a real
one, and measures its delay, processor use and memory: close every game first.

## Licence

x360ce is under the [GNU Lesser General Public License v3](../Native/lgpl-3.0.txt). `ViGEmClient.dll` is under the MIT
licence, copied beside it as `ViGEmClient.LICENSE.txt`.
