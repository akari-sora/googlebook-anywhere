# Googlebook OS as an app on an Android tablet

**English** · [繁體中文](README.zh-TW.md) · [简体中文](README.zh-CN.md) · [日本語](README.ja.md)

Google's official Googlebook OS (arm64 edition) as an app, beside the tablet's own Android. Part of [Googlebook Anywhere](../README.md).

**In development.** There is nothing to download yet, and there is no date. A first test version comes out when our repair of the separation between apps has passed all our tests. The code is not in this repo yet.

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
| In the background | Android pauses the app, and may end programs inside, even open ones |
| Switched off by us to start faster | 24 background packages of Googlebook OS. So these are missing: speech recognition and reading aloud, certificates that apps ask for (Key Chain), Health Connect, Android Switch, Cross-Device Services, AI wallpaper, and updates of some system lists. We did not try them one by one. Printing was off too in our earlier sessions with the speed settings on; now it stays on. Our first try, on 24 December with a newer test build, failed: the print window showed the page, but saving it as a PDF ended with an error. We are looking for the cause. [All names](../docs/BENCHMARKS.md#tablet) |
| Sound | Not there yet |
| Typing on a hardware keyboard | Right after a tap into a text field, keys can come about a second late, and typing in the same instant as the tap often goes wrong. In the first moments after Chrome has started, the address bar can let go of the tap again, and the word is lost: tap again, then type it again. Seen on an Android emulator; we have not looked for it on the tablet yet. [Counts](../docs/BENCHMARKS.md#late-keys) |
| Keyboard on the screen | No letters come up to tap (seen on the emulator), so typing needs a hardware keyboard for now: our app tells Googlebook OS that one is attached, even when there is none. With this setting off, typing on the screen worked on the tablet on 23 December, with an older build. We are working on a repair |
| Google's Recorder app | Closes itself within about two seconds after its start. Googlebook OS also starts it by itself after booting; we saw it close after 14 of 24 boots of Googlebook OS on 23 December. It probably checks its surroundings; we do not change that |
| Installing and updating apps | Apps installed or updated inside Googlebook OS do not start yet if they were made for Android 14 or newer. This includes updates of its own apps: once Chrome is updated, it no longer opens. After some time online, the Play Store updates itself and Google Play services, even if nobody has signed in; both then no longer work. The apps in the image as they come are not affected. Seen on an Android emulator, not on the tablet; we are working on it |
| Separation between apps | Missing: an app inside Googlebook OS can read the private files of another one. Do not sign in there with an account that matters to you. Seen on an Android emulator. A repair is written and in our tests; the app does not come out before they pass. The project's owner has approved the repair; nobody independent has checked it |
| Download | None yet |

Tested by us on one Galaxy Tab S9. Not tested: any other tablet.

## How fast

[![The first start of Chrome after Googlebook OS boots on the tablet, with our speed settings off and on, side by side in real time. Off: the clock stops at 42.37 s. On: the page is finished at 8.07 s, and the clock stops at 11.51 s, when Chrome's message has gone](../showcase/tablet-chrome.webp)](../showcase/tablet-chrome.mp4)

Left: our speed settings are switched off. Right: they are on. Both run in real time (23 December); the pink picture at 0 seconds is our test tool's mark for the launch command. Shown are the starts nearest to the median of each side; of two equally near ones, the earlier: start 4 with the settings off (AA4), 42.37 s, and start 4 with them on (AB4), 8.07 s. Chrome's message in the picture, “Chrome is loading flags from a command-line file …”, comes from the renderer setting that our app makes; it appears on both sides. At 8.07 s the page on the right is finished, but the message still covers its lowest visible lines; the clock runs on until the message has gone, in this start at 11.51 s. [Video](../showcase/tablet-chrome.mp4)

The first start of Chrome after Googlebook OS boots, from the launch command to the finished example.com page: medians of 12 starts each, in the second table 20, on one Galaxy Tab S9. Both columns are the same test build of our app. The test starts Chrome about 37 s after Googlebook OS has reported that it is up, while the system is still busy with its own start.

| 23 December | Speed settings off | Speed settings on |
|---|---|---|
| Page finished | 42.3 s | **8.05 s**, 5.2 times as fast (95% interval 4.9 to 6.6) |
| Page finished, message gone | 42.3 s | **11.5 s**, 3.6 times as fast (95% interval 3.5 to 4.0) |

The message comes from Chrome; our app's setting causes it. When the page is finished, it still covers the lowest visible lines in all 12 starts with the settings on. Both multiples are rounded down. On 20 December, with an older build, the message did not appear in any start: 41.5 s with the settings off and 8.6 s with them on. That was only 3 starts each, recorded in another way, and a step of our own may have made the 41.5 s longer ([details](../docs/BENCHMARKS.md#tablet)).

With the settings on, the 24 background packages in the list above do not run. Part of the gain comes from that: in earlier sessions this setting alone about halved the time. The other settings alone also make the start much faster. This is the same measurement without that setting, 20 starts each:

| Night of 23 to 24 December | Speed settings off | The other speed settings on |
|---|---|---|
| Page finished | 44.8 s | **14.5 s**, 3.1 times as fast (95% interval 2.8 to 3.3) |
| Page finished, message gone | 44.8 s | **15.1 s**, 2.9 times as fast (95% interval 2.7 to 3.1) |

Read this as about three times as fast; these multiples are rounded down too. When the page is finished, the message still covers the lowest visible lines in 18 of the 20 starts with the other settings on. Starts without a finished page: 1 with the settings off, 0 with the other settings on. How much that setting and the others each contribute cannot be calculated from the two tables. What earlier sessions showed: [details](../docs/BENCHMARKS.md#tablet).

Started 5 minutes after Googlebook OS has reported that it is up, Chrome's first start, until the page is finished, is 2.6 times as fast with the speed settings on (single pairs of starts: 1.7 to 2.8 times): 5.55 s off, 2.08 s on, medians of 6 starts each, same test build. By then the system itself had already started Chrome in the background, in all 12 starts. Chrome's own message was not seen in these starts, so there is no second figure. Measured in a separate session on the afternoon of 24 December; not to be compared with the other start times on this page. 24 background packages are switched off with the settings on.

A test tool gave the launch command, and Chrome had been compiled before. The clip shows one start of each side; the tables show the medians. Every start, all conditions and the earlier sessions: [docs/BENCHMARKS.md](../docs/BENCHMARKS.md#tablet).

## How it works

1. The app starts the programs of the official arm64 image as ordinary processes. There is no virtual machine: they run directly on the tablet's processor and kernel.
2. Their screen is drawn in the app's own window. The drawing goes through Turnip, the driver for the tablet's graphics chip from the Mesa project.
3. The tablet's own Android stays as it is and keeps running underneath. The app needs no root and no unlocked bootloader.
