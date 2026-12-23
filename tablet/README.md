# Googlebook OS as an app on an Android tablet

**English** · [繁體中文](README.zh-TW.md) · [简体中文](README.zh-CN.md) · [日本語](README.ja.md)

Google's official Googlebook OS (arm64 edition) as an app, beside the tablet's own Android. Part of [Googlebook Anywhere](../README.md).

**In development.** There is nothing to download yet, and there is no date. The code is not in this repo yet.

![Chrome showing a web page, on an Android tablet](../showcase/way-app.webp)

> This is not an official Google project.
>
> **Google's terms for the image.** Google's [download page](https://developers.google.com/googlebook) says: "Recovery image files are provided solely for use on your personal or organization-managed Googlebook devices and may not be disassembled, decompiled, reverse engineered, modified, or redistributed except as expressly permitted by the license terms accompanying your device." The page also says that downloading and using the software is subject to the [Google Terms of Service](https://policies.google.com/terms) and the [Google Privacy Policy](https://policies.google.com/privacy). This project contains no file from Google's recovery image and has no permission from Google. Read the terms and decide for yourself whether you may use the image this way.

## What works, and what does not

| | State |
|---|---|
| Desktop, windows, taskbar | Work in our tests |
| Chrome | Opens web pages |
| Android's limit on background processes | Can stay on: 12 starts and one 21-minute stay in the background |
| In the background | Android pauses the app, and may end programs inside, for example an open Terminal |
| Sound | Not there yet |
| Google's Recorder app | Closes itself about a second after its start (seen once). It probably checks its surroundings; we do not change that |
| Download | None yet |

Tested by us on one Galaxy Tab S9. Not tested: any other tablet.

## How fast

[![Opening a page in Chrome on the tablet, before and after our changes, side by side at 4 times the speed: 41.5 s and 8.6 s](../showcase/tablet-chrome.webp)](../showcase/tablet-chrome.mp4)

Chrome opens a page before and after our changes, at 4 times the speed (20 December 2026). [Video](../showcase/tablet-chrome.mp4)

The first opening of Chrome after a start, until the page is there. All numbers are medians, on one Galaxy Tab S9 where Chrome was already compiled.

| | Before our changes | After |
|---|---|---|
| 20 December | 41.5 s | **8.6 s**, 4.8 times faster |
| 22 December, other builds | 32.0 s | **9.25 s**, 3.5 times faster |
| 23 December, newer builds, 6 settings | not measured that day | **8.6 to 11.6 s** |

In 2 of the 72 starts of 23 December no page appeared. Compare within one day only. Every start and all conditions: [docs/BENCHMARKS.md](../docs/BENCHMARKS.md#tablet).

## How it works

1. The app starts the programs of the official arm64 image as ordinary processes. There is no virtual machine: they run directly on the tablet's processor and kernel.
2. Their screen is drawn in the app's own window. The drawing goes through Turnip, the driver for the tablet's graphics chip from the Mesa project.
3. The tablet's own Android stays as it is and keeps running underneath. The app needs no root and no unlocked bootloader.
