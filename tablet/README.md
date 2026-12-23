# Googlebook OS as an app on an Android tablet

**English** · [繁體中文](README.zh-TW.md) · [简体中文](README.zh-CN.md) · [日本語](README.ja.md)

Google's official Googlebook OS (arm64 edition) as an app, beside the tablet's own Android. Part of [Googlebook Anywhere](../README.md).

**In development.** There is nothing to download yet, and there is no date. The code is not in this repo yet.

[![Install an app: a drawn Galaxy Tab S9 with a real screenshot of the Googlebook desktop, where Chrome shows iana.org](../showcase/way-app.webp)](../showcase/way-app.mp4)

Cut out of this recording: the login, waiting time, and about 9 seconds in which Chrome says that it loads settings from a file. Our app sets one of them.

> This is not an official Google project.
>
> **Google's terms for the image.** Google's [download page](https://developers.google.com/googlebook) says: "Recovery image files are provided solely for use on your personal or organization-managed Googlebook devices and may not be disassembled, decompiled, reverse engineered, modified, or redistributed except as expressly permitted by the license terms accompanying your device." The page also says that downloading and using the software is subject to the [Google Terms of Service](https://policies.google.com/terms) and the [Google Privacy Policy](https://policies.google.com/privacy). This project contains no file from Google's recovery image and has no permission from Google. Read the terms and decide for yourself whether you may use the image this way.

## What works, and what does not

| | State |
|---|---|
| Desktop, windows, taskbar | Work in our tests |
| Chrome | Opens web pages |
| A line that Chrome shows | "Chrome is loading flags from a command-line file. Stability and security may be affected." The cause is one Chrome setting that our app sets (`--javaless-renderers=disabled`) |
| Android's limit on background processes | Can stay on: 12 starts and one 21-minute stay in the background |
| In the background | Android pauses the app, and may end programs inside, for example an open Terminal |
| Switched off by us to start faster | 25 background packages of Googlebook OS. So these are missing: speech recognition and reading aloud, certificates that apps ask for (Key Chain), Health Connect, Android Switch, Cross-Device Services, AI wallpaper, and updates of some system lists. We did not try them one by one. Printing was off too in all starts with the speed settings on; our newest build leaves it on, but we have not tried to print. [All names](../docs/BENCHMARKS.md#tablet) |
| Sound | Not there yet |
| Google's Recorder app | Closes itself within about two seconds after its start. Googlebook OS also starts it by itself after booting; we saw it close after 14 of 24 boots of Googlebook OS on 23 December. It probably checks its surroundings; we do not change that |
| Installing and updating apps | Apps installed or updated inside Googlebook OS do not start yet if they were made for Android 14 or newer. This includes updates of its own apps: once Chrome is updated, it no longer opens. After some time online, the Play Store updates itself and Google Play services, even if nobody has signed in; both then no longer work. The apps in the image as they come are not affected. Seen on an Android emulator, not on the tablet; we are working on it |
| Separation between apps | Missing: an app inside Googlebook OS can read the private files of another one. Do not sign in there with an account that matters to you. Seen on an Android emulator; we are working on it |
| Download | None yet |

Tested by us on one Galaxy Tab S9. Not tested: any other tablet.

## How fast

[![Opening a page in Chrome on the tablet with our speed settings off and on, side by side at 4 times the speed: 41.5 s and 8.6 s](../showcase/tablet-chrome.webp)](../showcase/tablet-chrome.mp4)

Left: our speed settings are switched off. Right: they are on. The clip runs at 4 times the speed (20 December 2026). [Video](../showcase/tablet-chrome.mp4)

The first start of Chrome after Googlebook OS boots, from the launch command to the finished page. All numbers are medians, on one Galaxy Tab S9 where Chrome was already compiled. A test tool gave the launch command. In each row, both columns are the same build of our app.

| | Speed settings off | Speed settings on |
|---|---|---|
| 20 December | 41.5 s | **8.6 s**, 4.8 times faster |
| 22 December | 32.0 s | **9.25 s**, 3.5 times faster |
| Night of 22 to 23 December | 37.1 s | **8.85 s**, 4.2 times faster |
| 23 December, 6 settings | not measured | **8.6 to 11.6 s** |

With the speed settings off, our own start script also compiled Chrome and six other apps again after every boot. We added that step ourselves on 10 December, and one of the settings turns it off. That may have made this side slower.

Much of the gain comes from programs that no longer run: one of the speed settings switches off the 25 packages in the list above. In an earlier session on 20 December the medians were 46.0 s with all speed settings off, 24.6 s with only this one on, and 9.0 s with the others on as well. The other settings also save a lot of time without it, so the two overlap: [details](../docs/BENCHMARKS.md#tablet).

**Newest settings, 23 December.** First Chrome start after boot, from launch command to the finished example.com page: median 12.4 s → 6.95 s against our own earlier settings, 20 pairs of runs. First text on screen: 11.8 s → 6.9 s, faster in 19 of 20.

In 2 of the 72 starts with the 6 settings no page appeared. Compare within one row only. Every start and all conditions: [docs/BENCHMARKS.md](../docs/BENCHMARKS.md#tablet).

## How it works

1. The app starts the programs of the official arm64 image as ordinary processes. There is no virtual machine: they run directly on the tablet's processor and kernel.
2. Their screen is drawn in the app's own window. The drawing goes through Turnip, the driver for the tablet's graphics chip from the Mesa project.
3. The tablet's own Android stays as it is and keeps running underneath. The app needs no root and no unlocked bootloader.
