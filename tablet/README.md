# Tablet module: Googlebook OS on an Android tablet

**English** · [繁體中文](README.zh-TW.md) · [简体中文](README.zh-CN.md) · [日本語](README.ja.md)

Runs Google's official Googlebook OS (arm64 edition) as an app, beside the tablet's own Android. Part of [Googlebook Anywhere](../README.md).

> **In development.** There is nothing to download yet, and there is no date. The code is not in this repo yet. This is not an official Google project.
>
> **Google's terms for the image.** Google's [download page](https://developers.google.com/googlebook) says: "Recovery image files are provided solely for use on your personal or organization-managed Googlebook devices and may not be disassembled, decompiled, reverse engineered, modified, or redistributed except as expressly permitted by the license terms accompanying your device." This project contains no Google file and has no permission from Google. Read the terms and decide for yourself whether you may use the image this way.

![Opening a page in Chrome on the tablet, before and after our changes, side by side at 4 times the speed: 41.5 s and 8.6 s](../showcase/tablet-chrome.webp)

Opening a page in Chrome before and after our changes, at 4 times the speed. After 28 seconds the old version still shows an empty window; the new one has shown the page since 8.6 seconds. [Full video](../showcase/tablet-chrome.mp4)

## What works, and what does not

| | State |
|---|---|
| Desktop, windows, taskbar | Work in our tests |
| Chrome | Opens web pages |
| Sound | Not there yet |
| Android's limit on background processes | Works with the limit on in our tests: 12 starts and one 21-minute stay in the background |
| Background | Android pauses the app and may end programs inside, for example an open Terminal |
| Google's Recorder app | Closes itself about a second after its start (seen once). It probably checks its surroundings; we do not change that |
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

On 23 December we measured two larger sessions with newer builds: 72 starts in 6 settings. The version without our changes was not measured again that day, so there is no multiple for them.

| Session and setting | Limit on background processes | Median | Every start, in seconds |
|---|---|---|---|
| A, that day's build | off | 10.3 (11 starts) | 6.74, 8.89, 12.21, 10.47, no page, 12.31, 10.33, 11.10, 10.82, 5.16, 9.24, 9.16 |
| A, with our faster path for system calls | off | **8.6** | 8.77, 9.91, 9.13, 5.91, 9.59, 6.50, 7.45, 4.93, 8.16, 9.54, 9.45, 8.53 |
| A, with Chrome's page processes from our own pool | off | 10.6 | 11.36, 12.22, 8.67, 8.83, 9.88, 10.75, 9.67, 10.62, 11.63, 10.02, 10.61, 11.17 |
| B, that day's build | off | 11.1 (11 starts) | 11.81, no page, 9.67, 10.55, 11.66, 12.34, 13.59, 10.25, 10.55, 11.13, 12.74, 11.10 |
| B, that day's build | on, Android's default | 11.6 | 13.72, 10.34, 11.20, 12.54, 11.33, 11.15, 13.40, 14.23, 10.22, 11.85, 10.77, 12.28 |
| B, with a reserve of processes prepared in advance; not adopted, because the login became slower | on | 10.4 | 9.54, 10.60, 8.17, 7.37, 10.49, 10.40, 11.73, 9.59, 10.91, 9.41, 11.24, 11.36 |

- **Compare within one day only.** Both versions of 22 December were other builds than those of 20 December, and the builds of 23 December are newer again. For 23 December, compare only within session A or within session B.
- **Android's limit on background processes** was in force only in the two settings marked "on". On 20 December it was not being enforced; on 22 December and in the other settings of 23 December it was switched off. With the limit on, 12 starts were about as fast as without it (medians 11.6 and 11.1 s), and the limit ended none of our processes. In one test with everything open and then 21 minutes in the background, the limit again ended none of them, the desktop was back in 0.7 s, and page, touch, keys and files worked. Android had ended some programs inside for lack of memory, among them the Terminal with its open shell. While the app is in the background, Android pauses it, so programs inside do not keep working there.
- **In 2 of the 72 starts no page appeared.** In one of them, the system process of Googlebook OS had crashed.
- **Chrome was already compiled on that tablet.** On a new installation, that is so from about one minute after the setup.
- The clip shows the two runs of 20 December that are the medians.

## How it works

1. The app starts the programs of the official arm64 image as ordinary processes. There is no virtual machine: they run directly on the tablet's processor and kernel.
2. Their screen is drawn in the app's own window. The drawing goes through Turnip, the driver for the tablet's graphics chip from the Mesa project.
3. The tablet's own Android stays as it is and keeps running underneath. The app needs no root and no unlocked bootloader.
