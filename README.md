# ![Googlebook Anywhere](showcase/hero.svg)

Google's official **Googlebook OS**, the desktop edition of Android 17, on machines it was not made for. See it on [the website](https://akari-sora.github.io/googlebook-anywhere/).

**English** · [繁體中文](README.zh-TW.md) · [简体中文](README.zh-CN.md) · [日本語](README.ja.md)

[![Open in your browser](showcase/button-browser.svg)](https://akari-sora.github.io/gbos-web/) [![Install on a computer](showcase/button-pc.svg)](docs/PC.en.md#quick-start)

## Four ways in

<table>
<tr><td width="40%" valign="top">

<picture><source media="(prefers-reduced-motion: reduce)" srcset="showcase/card-web-still.webp">![Mac with Googlebook OS in a Chrome tab: the desktop with the Settings window open](showcase/card-web.webp)</picture>

</td><td width="60%" valign="top">

**Open a web page**

**New.** Tested on Macs with an Apple M6

**You need** Chrome on a computer, about 5 GB of free memory and about 14 GB of disk space (7.7 GB for the file, up to 6 GB in the browser for a moment)

**Not yet:** internet, sound

**On your machine:** nothing changes outside the browser

[How to open it](web/README.md#quick-start)

</td></tr>
<tr><td width="40%" valign="top">

<picture><source media="(prefers-reduced-motion: reduce)" srcset="showcase/card-mac-still.webp">![A drawn Mac mini with a real picture of Googlebook OS in the app's window: Chrome shows iana.org](showcase/card-mac.webp)</picture>

</td><td width="60%" valign="top">

**Run it on a Mac**

**New.** Tested on one Mac mini M6 with macOS 27.0

**You need** a Mac with Apple silicon, macOS 14 or later, about 35 GB of disk space

**On your machine:** one folder, no sudo. One script builds the app

[How to build it](mac/README.md#quick-start)

</td></tr>
<tr><td width="40%" valign="top">

<picture><source media="(prefers-reduced-motion: reduce)" srcset="showcase/card-app-still.webp">![A drawn Galaxy Tab S9 with a real picture of the Googlebook desktop: Chrome shows iana.org](showcase/card-app.webp)</picture>

</td><td width="60%" valign="top">

**Install an app**

**Test version 0.1.0.** This package has run on an emulator only so far; private test builds of the same source ran on one Galaxy Tab S9. Do not sign in with an account that matters to you

**You need** an Android tablet with 8 GB of memory and 11 GB of free space

**Not yet:** typing without a keyboard

**On your machine:** one more app, no root

[How to install it](tablet/README.md#install-it)

</td></tr>
<tr><td width="40%" valign="top">

<picture><source media="(prefers-reduced-motion: reduce)" srcset="showcase/card-pc-still.webp">![Acer Chromebook Spin 714, started from a USB stick: a setup screen, in Chinese](showcase/card-pc.webp)</picture>

</td><td width="60%" valign="top">

**Install on a computer**

**Released, v0.3.8.** Earlier versions tested on one Acer Chromebook Spin 714 (engineering sample)

**You need** an x86-64 PC and a USB stick

**On your machine:** the stick is erased, and so is a disk you install to. A Spin 714 needs other firmware

**Repaired in v0.3.8:** with the images `generic-x86`, `rog-ally` and `amd-hx370` of v0.2.0 to v0.3.7, the whole computer can suddenly freeze. If you use one of them, build the image again and update; `git pull` alone is not enough. Until then, save often and keep a copy of important files somewhere else. [Release notes](https://gitlab.com/aa22396584/googlebook-anywhere/-/releases/v0.3.8)

[How to install it](docs/PC.en.md#quick-start)

</td></tr>
</table>

The devices, the browser window, the Mac's desktop and the tablet's own home screen are drawn. What Googlebook OS shows on them is real: recordings and screenshots (the PC is set to Chinese). The waits are cut out, and so is typing the PIN on the Mac.

[![Film, 60 seconds, no sound: Googlebook OS opening in a browser tab, on a Mac, on an Android tablet and on a PC](showcase/film-poster.webp)](showcase/film.mp4)

[Film, 60 seconds, no sound](showcase/film.mp4). On a later visit, the browser shows the desktop after about 0.3 s while its files are still in the computer's memory. When they have to be read from the disk, it takes about 0.4 s (measured on an Apple M6). The first start takes about 70 s on an otherwise idle M6 Mac, longer on a slower or busy computer.

> This is not an official Google project. The repo contains no file from Google's recovery image: the system goes from Google's server straight to your computer.
>
> **Google's terms for the image.** Google's [download page](https://developers.google.com/googlebook) says: "Recovery image files are provided solely for use on your personal or organization-managed Googlebook devices and may not be disassembled, decompiled, reverse engineered, modified, or redistributed except as expressly permitted by the license terms accompanying your device." The page also says that downloading and using the software is subject to the [Google Terms of Service](https://policies.google.com/terms) and the [Google Privacy Policy](https://policies.google.com/privacy). This project contains no file from Google's recovery image and has no permission from Google. Read the terms and decide for yourself whether you may use the image this way.

## Start

**Browser:** [open the page](https://akari-sora.github.io/gbos-web/) in Chrome and pick Google's file. Tried so far only on Macs with an Apple M6. To build it yourself: [web/BUILD.md](web/BUILD.md).

**Mac:** this builds the app.

```sh
git clone https://gitlab.com/aa22396584/googlebook-anywhere.git && cd googlebook-anywhere
mac/setup.sh --download-recovery
```

**PC:** this builds the image for your USB stick.

```sh
git clone https://gitlab.com/aa22396584/googlebook-anywhere.git && cd googlebook-anywhere
install/install.sh --work ~/gbos-work
```

Each of them needs a different file from Google, 7.7 to 7.9 GB. What you need first: [browser](web/README.md#quick-start), [Mac](mac/README.md#quick-start), [PC](docs/PC.en.md#quick-start).

<a id="at-a-glance"></a><a id="screenshots"></a><a id="status-kano-hardware"></a><a id="installation"></a><a id="1-switch-to-uefi-firmware-once"></a><a id="2-build-the-image-on-your-computer-about-1030-minutes-not-counting-the-77-gb-download"></a><a id="3-write-the-usb-stick-and-boot"></a><a id="4-install-to-the-kano-internal-disk-installer-stick"></a><a id="other-x86-64-computers-experimental-v02"></a><a id="report-your-machine"></a><a id="documentation"></a><a id="developers"></a>PC: [manual](docs/PC.en.md) · [downloads](https://gitlab.com/aa22396584/googlebook-anywhere/-/releases) · [release notes](docs/RELEASE-NOTES.md) · [earlier versions](docs/RELEASE-HISTORY.md)

## How fast

| | This project | Compared with |
|---|---|---|
| Browser: the saved desktop is back (M6 Mac) | **0.31 s** | 1.06 s, [wasmdroid](https://github.com/Aditya1404Sal/wasmdroid) with its phone system |
| Browser: the first start (otherwise idle M6 Mac) | **about 70 s** | wasmdroid is clearly faster here |
| Tablet: the first start of Chrome after Googlebook OS boots (Galaxy Tab S9) | **8.05 s**; **11.5 s** until Chrome's message has gone | 42.3 s with our speed settings switched off |
| Mac: from off to the login screen (M6 Mac, virtual machine with 4 GB, 1920x1080) | **2.75 s** | 18.06 s with all five changes switched off |

These are medians. Conditions, ranges and every single run: [docs/BENCHMARKS.md](docs/BENCHMARKS.md).

**Tablet:** measured with earlier test builds; test version 0.1.0 was not part of these tests. The test starts Chrome about 37 s after Googlebook OS has reported that it is up, while the system is still busy with its own start. With the speed settings on, 24 background packages of Googlebook OS do not run; version 0.1.0 switches off 17. Part of the gain comes from that: in earlier sessions this setting alone about halved the time. The other settings alone also make the start much faster. When the page is finished, a message from Chrome that our app's setting causes still covers its lowest visible lines in all 12 starts with the settings on. We do not count the message. If you wait until it has gone, it is 11.5 s and 3.6 times as fast (rounded down).

Started 5 minutes after Googlebook OS has reported that it is up, Chrome's first start, until the page is finished, is 2.6 times as fast with the speed settings on (single pairs of starts: 1.7 to 2.8 times): 5.55 s off, 2.08 s on, medians of 6 starts each, same test build. By then the system itself had already started Chrome in the background, in all 12 starts. Not to be compared with the other start times on this page.

## How it works

![Diagram: what comes from Google, from this project, from other open source projects and from your own machine, for the PC, the browser, the Mac and the tablet](showcase/how-it-works.svg)

- **PC:** a script makes Google's image start on your model, and signs it with your own key.
- **Browser:** Linux and an arm64 processor run as WebAssembly; your graphics card draws through WebGL.
- **Mac:** a virtual machine runs Google's partitions; only the one for the hardware is rebuilt. The Mac's graphics chip does the drawing.
- **Tablet:** no virtual machine. The programs run directly on the tablet's processor.

## Safety

- **PC:** writing the USB stick erases it, and a firmware change can brick a Chromebook. [Safety notes](docs/SAFETY.en.md)
- **Browser:** nothing is uploaded, and what you change is not kept. [Safety and privacy](web/README.md#safety-and-privacy)
- **Browser:** Android's SELinux protection is on there, but its verified boot is not, so enter nothing important.
- **Mac:** the virtual disk is a plain file, and its keys are kept by software. FileVault is what protects it on a lost Mac. [Details](mac/README.md#safety-and-privacy)
- **Tablet:** no root, no unlocked bootloader.
- **Tablet:** treat the apps inside as not separated from each other, and do not sign in with an account that matters to you. [Details](tablet/README.md#keys-and-passwords)

<a id="repo-layout"></a>
## Contributing

Reports from other machines help most. Start with the [contributing guide](docs/CONTRIBUTING.en.md) and its [good first tasks](docs/CONTRIBUTING.en.md#good-first-tasks). Issues and merge requests go to [GitLab](https://gitlab.com/aa22396584/googlebook-anywhere); [GitHub](https://github.com/akari-sora/googlebook-anywhere) is a read-only mirror. What changed: [CHANGELOG.md](CHANGELOG.md).

## License and thanks

GPL-3.0-or-later, Copyright 2026 ImL1s ([full text](LICENSE)), with exceptions in [`tools/minigbm/`](docs/PC.en.md#license), [`web/`](web/LICENSES.md) and [`mac/`](mac/LICENSES.md). The browser module stands on [unkernel](https://github.com/pithings/unkernel) by Pooya Parsa and [wasmdroid](https://github.com/Aditya1404Sal/wasmdroid) by Aditya Salunkhe. The Mac module stands on [gbos-vm](https://github.com/skylartaylor/gbos-vm) by Skylar Taylor-Barrick.

Googlebook, Android and Chrome are names of Google products. This project is not connected with Google.
