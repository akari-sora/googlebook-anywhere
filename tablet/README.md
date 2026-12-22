# Tablet module: Googlebook OS on an Android tablet

**English** · [繁體中文](README.zh-TW.md) · [简体中文](README.zh-CN.md) · [日本語](README.ja.md)

Runs Google's official Googlebook OS (arm64 edition) as an app, beside the tablet's own Android. Part of [Googlebook Anywhere](../README.md).

> **In development.** There is nothing to download yet, and there is no date. The code is not in this repo yet. This is not an official Google project.

![Opening a page in Chrome on the tablet, before and after our changes, side by side at 4 times the speed: 41.5 s and 8.6 s](../showcase/tablet-chrome.webp)

Opening a page in Chrome before and after our changes, at 4 times the speed. After 28 seconds the old version still shows an empty window; the new one has shown the page since 8.6 seconds. [Full video](../showcase/tablet-chrome.mp4)

## What works, and what does not

| | State |
|---|---|
| Desktop, windows, taskbar | Work in our tests |
| Chrome | Opens web pages |
| Sound | Not there yet |
| Android's limit on background processes | With the limit on, the app does not run reliably yet |
| Download | None yet |

Tested by us on one Galaxy Tab S9. Not tested: any other tablet.

## Measured results

The first opening of Chrome after a start, until the page is there, in seconds (December 2026):

| | Before our changes | After |
|---|---|---|
| 20 December, every run | 39.3, 41.5, 44.2 | 8.53, 8.59, 9.20 |
| 20 December, median | 41.5 | **8.6**, 4.8 times faster |
| 22 December, every run | 30.3, 32.0, 38.3 | 5.8, 9.25, 13.5 |
| 22 December, median | 32.0 | **9.25**, 3.5 times faster |

- **Compare within one day only.** Both versions of 22 December were other builds than those of 20 December.
- **Android's limit on background processes was not in force.** On 20 December it was not being enforced, on 22 December it was switched off. With the limit on, the times have not been measured.
- **Chrome was already compiled on that tablet.** On a new installation, that is so from about one minute after the setup.
- The clip shows the two runs of 20 December that are the medians.

## How it works

1. The app starts the programs of the official arm64 image as ordinary processes. There is no virtual machine: they run directly on the tablet's processor and kernel.
2. Their screen is drawn in the app's own window. The drawing goes through Turnip, the driver for the tablet's graphics chip from the Mesa project.
3. The tablet's own Android stays as it is and keeps running underneath. The app needs no root and no unlocked bootloader.
