# x360ce Lite

Changes the sensitivity of the right stick outside the game: one value for hip fire, another while the left trigger is
held (ADS). Everything else on the controller passes through unchanged, vibration and the Guide button included.

It is one small native program with one window. It reads your XInput controller up to 1000 times a second and feeds a
virtual Xbox 360 controller through the [ViGEmBus](https://github.com/nefarius/ViGEmBus) driver, which must be installed.

## Before you play online

Some online games ban programs that remap controller input. Activision's
[security policy](https://support.activision.com/articles/call-of-duty-security-and-enforcement-policy) lists "input
mapping software" as unauthorized. Call of Duty has its own ADS sensitivity multipliers: use those there, and do not run
this program with it. x360ce Lite does nothing to hide itself or its virtual controller.

## Use

1. Start `x360ce-lite.exe`. Keep `ViGEmClient.dll` beside it.
2. Set `Hip fire` and `ADS`, from 10 % to 200 %. 100 % leaves the stick exactly as it is.
3. Minimise the window to the notification area. It keeps working there; closing it unplugs the virtual controller.

With several controllers connected, press a button on the one to use.

- **Below 100 %** the stick turns more slowly, at the edge too. The game's own dead zone also takes up more of the travel:
  lower it in the game if small movements stop registering.
- **Above 100 %** the stick reaches full speed before its edge. The top speed itself does not rise: for that, raise the
  sensitivity in the game.

Settings are kept in `%APPDATA%\x360ce-lite\settings.ini`. `AdsOn` and `AdsOff` there, from 0 to 255, set how far the left
trigger is pulled when ADS starts and ends. `AdsOff` must be the smaller one.

## Your real controller must be hidden from the game

The game sees two controllers: the real one and the virtual one. If it reads the real one, nothing changes; if it reads
both, they fight each other. [HidHide](https://github.com/nefarius/HidHide) hides the real one. In its configuration
program, add `x360ce-lite.exe` to the applications, tick the real controller under devices, and turn hiding on.
[Help.HidHide](../docs/Help.HidHide.md) names a problem it causes on some computers.

Without HidHide it can work in a game that uses only the first controller, if you start x360ce Lite before you turn the
real controller on.

## Build

Run `build.cmd`. It needs only the C++ tools of Visual Studio 2022 or later, and writes the program to `build`. It also runs
`sens_tests.exe`. `build\lite_e2e.exe --run` tests the whole program with a second virtual controller in place of a real
one, and measures its delay, processor use and memory: close every game first.

## Licence

x360ce is under the [GNU Lesser General Public License v3](../Native/lgpl-3.0.txt). `ViGEmClient.dll` is under the MIT
licence, copied beside it as `ViGEmClient.LICENSE.txt`.
