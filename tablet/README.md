# Googlebook OS as an app on an Android tablet

**English** · [繁體中文](README.zh-TW.md) · [简体中文](README.zh-CN.md) · [日本語](README.ja.md)

> **This is a test version (0.1.0).**
>
> - **Do not sign in with an account that matters to you.**
> - Treat the apps inside as not separated from each other. The project's owner approved our repair of the separation; it has had no independent review.
> - So far we have run this exact package on an emulator only. On 1 January 2027 two private test builds of this source version, with a different set of switches from the public package, were started eight times in all in two short sessions on one Samsung Galaxy Tab S9, with every tap made by a test program and none by hand: the desktop came up each time, Files opened in both tries, Chrome opened by its icon in three of four tries, and one web address typed on the on-screen keyboard opened its page after a brief error page. We have not started the public package itself on a tablet.
> - This is not an official Google project.
>
> **Google's terms for the image.** Google's [download page](https://developers.google.com/googlebook) says: "Recovery image files are provided solely for use on your personal or organization-managed Googlebook devices and may not be disassembled, decompiled, reverse engineered, modified, or redistributed except as expressly permitted by the license terms accompanying your device." The page also says that downloading and using the software is subject to the [Google Terms of Service](https://policies.google.com/terms) and the [Google Privacy Policy](https://policies.google.com/privacy). This project contains no file from Google's recovery image and has no permission from Google. Read the terms and decide for yourself whether you may use the image this way.

Google's official Googlebook OS (arm64 edition) as an app, beside the tablet's own Android. Part of [Googlebook Anywhere](../README.md).

**[Download test version 0.1.0](https://gitlab.com/aa22396584/googlebook-anywhere/-/releases/tablet-v0.1.0)** · [Install it](#install-it) · [Known points](#known-points)

[![Install an app: a drawn Galaxy Tab S9 with a real screenshot of the Googlebook desktop, where Chrome shows iana.org](../showcase/way-app.webp)](../showcase/way-app.mp4)

Recorded with an earlier test build. Cut out of this recording: the login, waiting time, and about 9 seconds in which Chrome says that it loads settings from a file. Our app sets one of them.

## What you need

- **A Galaxy Tab S9 with Android 16.** We have tested on one Galaxy Tab S9 and on no other tablet. The app installs on Android 15 or newer. It needs a 64-bit ARM processor and 8 GB of memory, and it says so if it knows that it cannot run on your device.
- **11 GB of free space.** The download from Google is 2.8 GB of it.
- **Wi-Fi and a charger.** With less than 15% battery, the setup only starts on the charger.
- **A keyboard.** Typing needs a keyboard for now.

You do not need root, an unlocked bootloader or a Google account.

## Install it

1. On the tablet, open the [release page](https://gitlab.com/aa22396584/googlebook-anywhere/-/releases/tablet-v0.1.0) and download `googlebook-tablet-0.1.0.apk`. Its checksum is in the `.sha256` file beside it.
2. Open the downloaded file. Android asks whether the app you opened it with, for example your browser, may install unknown apps. Allow it, and install. You can take the permission back afterwards.
3. Open **Googlebook Anywhere** in the tablet's app list. The app does not contain Google's files. It shows Google's terms first. Read them.
4. If you decide to go on, tap "I have read the terms: download from Google (2.8 GB)". The app downloads the recovery image from Google's own server (dl.google.com), checks every file and unpacks it. If the connection breaks, start again: what was checked is kept. If you have the image already, tap "I have read the terms: use a recovery.zip I already have".
5. Googlebook OS then starts by itself, with Google's setup. You can go through it without a Google account, as we did.

Samsung's Auto Blocker can stop apps that do not come from a store, and Google Play Protect may ask to check the app. We have not tried this version with either of them yet.

If the app says "Google changed the file that this app was made for", look for a newer version of the app.

**Leaving and coming back:** Leave the app with the Home button and come back: it goes on where it was. If you swipe it out of the recent apps, or close its window, the whole system starts again next time.

## Update and remove

- **Update:** download the newer APK from the [releases](https://gitlab.com/aa22396584/googlebook-anywhere/-/releases) and open it. Do not uninstall the old version first: that deletes everything inside. The app does not update itself.
- **What an update cannot do:** An update of this app cannot replace every part of a system that is already installed. If a later version repairs one of those parts, the system has to be installed again, and everything saved in it is lost.
- **Remove:** uninstall the app like any other. This deletes Googlebook OS with all apps, files, settings and keys in it. Clearing the app's data does the same. There is no backup.

## What works

| | State |
|---|---|
| Desktop, windows, taskbar | Work in our tests |
| Chrome | Opens web pages |
| Sound | Heard on the tablet |
| Mouse | On the tablet, with a mouse made by Android's own test tool: moving the pointer works. The wheel, marking text and right click work in the recording, but our test did not count them. Opening, moving, resizing and closing a window work by commands, without a mouse device. Not tried: a real mouse, by cable or Bluetooth |
| Apps | Apps made for Android 14 or newer start too (seen on an emulator). We have never signed in to a Google account, so getting apps from Google Play is not tried |
| Android's limit on background processes | Can stay on: 12 starts and one 21-minute stay in the background, with an earlier test build |
| In the background | Android pauses the app, and may end programs inside, even open ones |

We tested earlier builds on one Galaxy Tab S9; "on the tablet" on this page means those. Not tested: any other tablet. Where this page names an emulator, we saw it there and not on the tablet.

## Known points

### Files and Google's programs

| | What happens |
|---|---|
| Saving files | Files cannot be saved to Downloads yet; printing to PDF shows the preview but cannot save it. |
| Google's updates | Google's programs inside Googlebook OS are not updated in this version, security updates included. Google Play tries and gives up. |
| Recorder | Google's Recorder app does not open. It has its own protection against changed systems, and we leave that alone. |
| Terminal | The Terminal does not work in this version yet. |
| Four missing apps | Four of Google's apps are not in the app list: the iOS hub, Tips, and two factory test tools. They need a Bluetooth adapter or a service that only the real device has, and closed right after they were opened. |
| Downloads over Wi-Fi only | The system inside treats the connection as metered. A download set to "Wi-Fi only" can wait without end (seen with the Terminal in an emulator). |
| About device | About device shows "Model: unknown". We leave it so on purpose: the image's own value would be the name of a real computer. |

### Typing, Chrome and windows

| | What happens |
|---|---|
| Typing | Typing needs a keyboard for now. |
| First letter in the address bar | With a keyboard attached, the first letter can be lost in Chrome's address bar when you begin to type at the moment of the tap. In an emulator none of 16 addresses came whole with no pause, and 48 of 48 with a pause of 0.06 seconds or more; nobody has counted it on a tablet. |
| Address bar right after the start | Right after Chrome has started, the cursor can leave the address line again. What you type then is lost, up to the whole address (seen for letters begun up to 0.8 seconds after the tap, on an emulator). Tap the address line again and type. |
| Many tabs | With many tabs open, or when you open several programs one after the other, Chrome may load an older tab again when you go back to it. Text typed into such a tab is lost. |
| A window behind another | A web page in a window behind the front one can be ended, even when you can still see the window (seen on an emulator). |
| Chrome's notice | Chrome shows a notice about a command-line file. It is ours: it keeps web pages inside the app, so that Android does not end them. |
| "Download link" | Do not use "Download link" on a link to a web page: Chrome then closes by itself, several times within some minutes. In one test it stopped after about five times. It stops at once if you open Chrome, press Ctrl+J and click the X beside the download. |
| A window that disappears | If you pull a full-size window down and let go exactly where you took it, it can disappear. Open the overview and tap it: it is back. |

### Sound

| | What happens |
|---|---|
| Alarms and timers | Alarms and timers show their card but make no sound. |
| Other sounds | Ringtones, notification sounds and apps that use Android's standard player make no sound. |
| Microphone | Googlebook OS gets no microphone. |
| Behind other apps | The sound stops while the app is not on the screen. |
| Two videos | If two videos play at once when you leave the app, only one goes on after you come back. It is not always the one in front (seen on an emulator). |

### Starting and running

| | What happens |
|---|---|
| Quick settings | The quick settings can get stuck while they close: the panel is gone, but clicks on the desktop and in windows do nothing. The taskbar still works. Way out: close our app (swipe it away in the tablet's list of recent apps), start it again and pick your user. We have seen this in an emulator only, once in 40 starts. Whether it happens on a tablet is not known. |
| The very first start | At the very first start of a fresh installation, some or all of the background programs are still on; from the second start on they are switched off. |
| A night on the charger | Not tried: a night on the charger with the screen off. On an emulator Android's nightly clean-up removed files of the system in the app, and it no longer started; this version moves them out of its reach. |
| More than one user | Adding users and guest mode are switched off in this version. Settings then says "Blocked by work policy"; that is this app, not your employer. |

### Switched off by us

To start faster, the app switches off 17 background packages of Googlebook OS. Nobody has tried what happens when a user looks for one of them. You may miss these six:

| Package | What is missing |
|---|---|
| Android System Intelligence | Live Caption, translation of text on the screen, suggested apps and replies, information at a glance, moving wallpaper effects |
| Android Switch | Copying apps, data and settings from an older device, also during the setup |
| AI wallpaper | Making a wallpaper from a description |
| Health Connect | The page where apps ask for health data; without it they cannot get any |
| Ad Privacy | The page for ad topics in Settings. Apps get no topics either |
| Search Engine Selector | The question for a browser and a search engine during the setup. Both can be changed later |

<details>
<summary>The names of all 17</summary>

The six above:

- `com.google.android.as`
- `com.google.android.apps.restore`
- `com.google.android.apps.aiwallpapers`
- `com.google.android.healthconnect.controller`
- `com.google.android.adservices.api`
- `com.google.android.apps.setupwizard.searchselector`

The other eleven do work in the background that has no use in this app:

- `com.google.android.as.oss`
- `com.google.android.federatedcompute`
- `com.google.android.ondevicepersonalization.services`
- `com.google.android.partnersetup`
- `com.android.providers.partnerbookmarks`
- `com.android.devicelockcontroller`
- `com.google.android.desktop.repairmode`
- `com.android.devicediagnostics`
- `com.android.dynsystem`
- `com.android.traceur`
- `com.android.localtransport`

</details>

## Keys and passwords

**Do not keep anything in Googlebook OS that you could not afford to lose, or to have read by others.**

- **No screen lock inside.** A PIN, pattern or password for the screen cannot be set yet. Settings takes a PIN and goes on as if it were set, but nothing is. Your tablet's lock protects the desktop: whoever can use the unlocked tablet can use it.
- **Software protection only.** Keys and passwords inside are not protected by the tablet's secure hardware. The main key is a fixed value that stands in Android's public source code. Anyone who gets a copy of the app's private files can read the keys and sign-ins stored there.
- **Other apps on the tablet.** Android keeps them away from these files. On a rooted tablet it does not.
- **Apps inside Googlebook OS.** Treat the apps inside as not separated from each other: the repair has had no independent review. Install only apps you trust.
- **Banking apps** and others that ask for secure hardware may refuse to run.

## How fast

These figures come from earlier test builds, in which 24 background packages were switched off ([all names](../docs/BENCHMARKS.md#tablet)). Version 0.1.0 switches off 17. It was not part of these measurements.

[![The first start of Chrome after Googlebook OS boots on the tablet, with our speed settings off and on, side by side in real time. Off: the clock stops at 42.37 s. On: the page is finished at 8.07 s, and the clock stops at 11.51 s, when Chrome's message has gone](../showcase/tablet-chrome.webp)](../showcase/tablet-chrome.mp4)

Left: our speed settings are switched off. Right: they are on. Both run in real time (23 December); the pink picture at 0 seconds is our test tool's mark for the launch command. Shown are the starts nearest to the median of each side; of two equally near ones, the earlier: start 4 with the settings off (AA4), 42.37 s, and start 4 with them on (AB4), 8.07 s. Chrome's message in the picture, “Chrome is loading flags from a command-line file …”, comes from the renderer setting that our app makes; it appears on both sides. At 8.07 s the page on the right is finished, but the message still covers its lowest visible lines; the clock runs on until the message has gone, in this start at 11.51 s. [Video](../showcase/tablet-chrome.mp4)

The first start of Chrome after Googlebook OS boots, from the launch command to the finished example.com page: medians of 12 starts each, in the second table 20, on one Galaxy Tab S9. Both columns are the same test build of our app. The test starts Chrome about 37 s after Googlebook OS has reported that it is up, while the system is still busy with its own start.

| 23 December | Speed settings off | Speed settings on |
|---|---|---|
| Page finished | 42.3 s | **8.05 s**, 5.2 times as fast (95% interval 4.9 to 6.6) |
| Page finished, message gone | 42.3 s | **11.5 s**, 3.6 times as fast (95% interval 3.5 to 4.0) |

The message comes from Chrome; our app's setting causes it. When the page is finished, it still covers the lowest visible lines in all 12 starts with the settings on. Both multiples are rounded down. On 20 December, with an older build, the message did not appear in any start: 41.5 s with the settings off and 8.6 s with them on. That was only 3 starts each, recorded in another way, and a step of our own may have made the 41.5 s longer ([details](../docs/BENCHMARKS.md#tablet)).

With the settings on, these 24 background packages do not run. Part of the gain comes from that: in earlier sessions this setting alone about halved the time. The other settings alone also make the start much faster. This is the same measurement without that setting, 20 starts each:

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

## Source code and licences

- The [release](https://gitlab.com/aa22396584/googlebook-anywhere/-/releases/tablet-v0.1.0) holds the app, its checksum, our source code, and the source archives of erofs-utils, lz4, zstd and the key store program.
- The app shows the licences of all its parts under "Licences".
- We have not yet built all inputs from their original sources in one run; every input is checked by its sha256.
