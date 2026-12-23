# ![Googlebook Anywhere](showcase/hero.svg)

Google's official **Googlebook OS**, the desktop edition of Android 17, on machines it was not made for: a PC, a browser tab, a Mac and, still in development, an Android tablet.

**English** · [繁體中文](README.zh-TW.md) · [简体中文](README.zh-CN.md) · [日本語](README.ja.md)

![Googlebook OS in a browser tab, in real time: a saved desktop is on screen about 0.3 seconds after the page opens, then Settings and Files are opened](showcase/browser-return.webp)

Real time, in a browser tab: a later visit. It starts from the saved desktop, which had been left alone once for about two minutes; then Settings and Files open. The first use takes clearly longer. [Full video, 1080p](showcase/browser-return.mp4) · No pictures? See the [project page](https://gitlab.com/aa22396584/googlebook-anywhere).

> This is not an official Google project. The repo contains no Google files: you download the official image from Google yourself, or a script does it on your computer, and everything is built and kept on your side.
>
> **Google's terms for the image.** Google's [download page](https://developers.google.com/googlebook) says: "Recovery image files are provided solely for use on your personal or organization-managed Googlebook devices and may not be disassembled, decompiled, reverse engineered, modified, or redistributed except as expressly permitted by the license terms accompanying your device." This project contains no Google file and has no permission from Google. Read the terms and decide for yourself whether you may use the image this way.

## Four ways to run it

| PC | Browser | Mac | Tablet |
|---|---|---|---|
| ![Welcome screen in Chinese on an Acer Chromebook Spin 714](showcase/module-pc.webp) | ![Desktop in a browser tab with two open windows, Settings and Files](showcase/module-browser.webp) | ![Desktop of Googlebook OS in a virtual machine on a Mac, without an account](showcase/module-mac.webp) | ![Chrome showing a web page, on an Android tablet](showcase/module-tablet.webp) |
| **Released, v0.3.6** | **New** | **New** | **In development** |

- **PC**: boots an x86-64 computer into Googlebook OS, from a USB stick or from the internal disk. Tested by us on one Acer Chromebook Spin 714 (KANO), an engineering sample. [Quick start](#pc) · [Manual](docs/PC.en.md)
- **Browser**: boots the arm64 edition inside one browser tab, from the image file you choose. Tested by us with Chrome 159 on Macs with Apple silicon. [Quick start](#browser) · [More](web/README.md)
- **Mac**: runs the arm64 edition in a virtual machine, in a window of its own. Built from source on your Mac. Tested by us on one Mac mini M6 with macOS 27.0. [Quick start](#mac) · [More](mac/README.md)
- **Tablet**: runs the arm64 edition as an app beside the tablet's own Android, without root and without unlocking the bootloader. No download yet. Tested by us on one Galaxy Tab S9. [What works so far](tablet/README.md)

## Quick start

### PC

You need a Linux x86-64 computer (or Windows with WSL2, or macOS with Docker), 80 GB of free disk space and a USB stick. The download is 7.7 GB; the build takes 10 to 30 minutes. `install/install.sh --check-host` tells you whether this computer has everything the build needs, and names the missing packages. It downloads nothing.

```sh
git clone https://gitlab.com/aa22396584/googlebook-anywhere.git
cd googlebook-anywhere
install/install.sh --work ~/gbos-work
sudo install/write-usb.sh ~/gbos-work/build/image/googlebook-kano.img /dev/disk/by-id/usb-<your-stick>
```

The last line erases the stick. A Spin 714 first needs [UEFI firmware](docs/FIRMWARE.en.md), a step that can brick the machine. For another PC, read [Other x86-64 computers](docs/PC.en.md#other-x86-64-computers-experimental-v02) first: that profile is experimental.

| Real hardware (KANO), welcome screen | Real hardware (KANO), setup | QEMU, `generic-x86` profile |
|---|---|---|
| ![Welcome screen on KANO hardware, in Chinese](docs/images/kano-welcome.png) | ![Setup wizard on KANO hardware, in Chinese](docs/images/kano-setup.png) | ![Welcome screen of the generic-x86 image in QEMU](docs/images/generic-x86-qemu.png) |

- Downloads and release notes: [GitLab Releases](https://gitlab.com/aa22396584/googlebook-anywhere/-/releases) (current version: [release notes](docs/RELEASE-NOTES.md), earlier versions: [history](docs/RELEASE-HISTORY.md))
- The full manual used to be this page and is now [docs/PC.en.md](docs/PC.en.md): <a id="at-a-glance"></a>[at a glance](docs/PC.en.md#at-a-glance) · <a id="screenshots"></a>[screenshots](docs/PC.en.md#screenshots) · <a id="status-kano-hardware"></a>[status on hardware](docs/PC.en.md#status-kano-hardware) · <a id="installation"></a><a id="1-switch-to-uefi-firmware-once"></a><a id="2-build-the-image-on-your-computer-about-1030-minutes-not-counting-the-77-gb-download"></a><a id="3-write-the-usb-stick-and-boot"></a><a id="4-install-to-the-kano-internal-disk-installer-stick"></a>[installation](docs/PC.en.md#installation) · <a id="other-x86-64-computers-experimental-v02"></a>[other x86-64 computers](docs/PC.en.md#other-x86-64-computers-experimental-v02) · <a id="report-your-machine"></a>[report your machine](docs/PC.en.md#report-your-machine) · <a id="documentation"></a>[all documents](docs/PC.en.md#documentation) · <a id="developers"></a>[developers](docs/PC.en.md#developers)

### Browser

You need macOS or Linux, Chrome, git, curl, Node.js 24 or later, and Docker, which builds our three parts from source because no release holds them yet. The first build took us 26 to 40 minutes. Plan for about 15 GB of disk for the build and 9 GB for the downloads, 7.7 GB of it Google's file, and keep another 11 GB free for the browser.

Tested so far: the build on a Linux computer (arm64), and the page in Chrome 159 on Macs with Apple silicon. Not tested: the build on macOS or x86-64, and the page on Linux, on Windows or in other browsers.

```sh
git clone https://gitlab.com/aa22396584/googlebook-anywhere.git
cd googlebook-anywhere
web/run.sh --build --download-recovery
```

Open the address it prints in Chrome on the same computer, and choose the recovery file in the page. When the desktop is ready, leave it alone for about two more minutes, just once: apps then open faster on every later visit. What the browser keeps for the next visit, all options and the limits: [web/README.md](web/README.md).

### Mac

You need a Mac with Apple silicon, macOS 14 or later, Apple's Command Line Tools (`xcode-select --install`) and about 35 GB of free disk space. The downloads are about 10.7 GB, 7.9 GB of it Google's file. The build took us 8 to 10 minutes on an M5 Ultra. There is no finished app to download; everything is built on your Mac.

Tested so far: the build on an M5 Ultra, and the virtual machine on a Mac mini M6 with macOS 27.0. Built for macOS 14 or later, run only on macOS 27.0 (M6).

```sh
git clone https://gitlab.com/aa22396584/googlebook-anywhere.git
cd googlebook-anywhere
mac/setup.sh --check
mac/setup.sh --download-recovery
```

At the end it prints the line that opens the app. Opened from off, the app shows the login screen after 2.78 s. Closing the window pauses the machine, and opening the app again brings the lock screen after 0.20 s. Key storage is in software, because a virtual machine has no security chip. Options, limits and every number: [mac/README.md](mac/README.md). It stands on [gbos-vm](https://github.com/skylartaylor/gbos-vm) by Skylar Taylor-Barrick.

### Tablet

In development, and there is nothing to download yet. An app starts the programs of the official arm64 image as ordinary processes and draws their screen in its own window; the tablet's own Android keeps running underneath. There is no sound yet.

![Opening a page in Chrome on the tablet, before and after our changes, side by side at 4 times the speed: 41.5 s and 8.6 s](showcase/tablet-chrome.webp)

The first opening of Chrome after a start became **3.5 to 4.8 times faster**: from 41.5 s to 8.6 s on 20 December 2026, and from 32.0 s to 9.25 s on 22 December with other builds. Medians of 3 runs each, on one Galaxy Tab S9; on 22 December the single runs after our changes took from 5.8 s to 13.5 s. Two larger sessions on 23 December with newer builds, 72 starts in 6 settings, gave medians from 8.6 to 11.6 s; in 2 starts no page appeared. The version without our changes was not measured again that day, so there is no multiple for them. The clip shows 20 December. [Full video](showcase/tablet-chrome.mp4)

Two conditions belong to the multiples: Android's limit on background processes was not in force, and Chrome was already compiled on that tablet. With Android's limit on, 12 starts were about as fast as without it (medians 11.6 and 11.1 s), and the limit ended none of our processes. In one test with everything open and then 21 minutes in the background, the limit again ended none of them, the desktop was back in 0.7 s, and page, touch, keys and files worked. Android had ended some programs inside for lack of memory, among them the Terminal with its open shell. While the app is in the background, Android pauses it, so programs inside do not keep working there. Every run and the known limits: [tablet/README.md](tablet/README.md).

## Measured results

| What was measured | This project | Compared with | Runs |
|---|---|---|---|
| Browser, return visit: until the first picture | **0.31 s** | 1.06 s, [wasmdroid](https://github.com/Aditya1404Sal/wasmdroid) | 10 each |
| Browser, return visit: until the restored system answers a command | **0.54 s** | 1.45 s, wasmdroid | the same 10 |
| Tablet, first opening of Chrome: until the page is there | **8.6 to 11.6 s**, medians of four sessions | 32.0 and 41.5 s, before our changes, in the first two | 3 each in the first two, 11 or 12 per setting in the later two |
| Mac, cold start of the virtual machine: until the login screen | **2.38 s** | 17.76 s, with our changes switched off | 4 and 5 |

Conditions of the browser rows: one Mac with Apple silicon (M6), headless Chromium 159, the two projects taking turns, both read from the same computer with the files already in its cache, different systems and screen sizes, the screen sampled every 50 ms. Our desktop was the page's second save, made after it had been left alone for about two minutes; from the first save, the answer takes about twice as long. The numbers are medians, measured with commit `6de22d8` of `web/`. [Every run](web/bench/results/2026-12-23-return-visit.json)

Conditions of the tablet row: one Galaxy Tab S9, Chrome already compiled on it, Android's limit on background processes in force only in two of the six settings of 23 December (medians 11.6 and 10.4 s). [Every run](tablet/README.md)

Conditions of the Mac row: one Mac with an M6 chip, the virtual machine started from off without a saved state, its disk set up before (setup wizard done, PIN set), its files already in the Mac's cache. Both versions took turns, and the numbers are medians. A fifth run of ours is left out because the Mac was short of memory; with it, the median is 2.39 s. A test tool started the app for these numbers. Opened by macOS, as after a double-click, it took 2.78 s to the login screen, and 0.20 s to the lock screen when opened again (medians of 6 runs). Every run: [cold starts](showcase/results/2026-12-23-mac-start.json), [the app](showcase/results/2026-12-23-mac-app.json)

![Return visit side by side: this project shows its desktop after 0.31 s, wasmdroid its phone after 1.06 s](showcase/browser-race.webp)

Real time, two separate runs on the same computer, for each project the one nearest to its median: 0.31 s and 1.06 s. [Full video](showcase/browser-race.mp4)

- **The two browser projects run different systems.** Ours is the official desktop image at 1920x1080 with 8 virtual processors. wasmdroid runs LineageOS on a phone screen with 4. The numbers compare how fast a saved machine comes back, nothing else.
- **The first picture is the whole desktop**, with the taskbar, the icons and the calendar card; only the clock still shows the time when it was saved. It appears 3.4 times as fast as wasmdroid's (medians: 314.5 and 1064.5 ms).
- **Our first visit is clearly slower** than wasmdroid's when both start their system from zero, and before that ours has to read Google's file once. wasmdroid's normal first visit loads a finished saved phone from its server. We cannot offer that, because it would contain Google's code. Counted numbers will follow; they will run until the icons are drawn and a click gets an answer.
- What works on PC hardware, and how each point was checked, is in the [status table of the PC manual](docs/PC.en.md#status-kano-hardware).

## How it works

![Diagram: what comes from Google, from this project, from other open source projects and from your own machine, for the PC, the browser and the tablet](showcase/how-it-works.svg)

- **PC:** a script turns the official image into one that starts from UEFI, with a vendor partition for your model, and signs it with your own key.
- **Browser:** Linux and an arm64 processor run as WebAssembly. The official partitions stay unchanged and are only read. Drawing goes through WebGL to your graphics card.
- **Mac:** QEMU runs the official partitions in a virtual machine, with the part for the hardware rebuilt. Drawing goes through Mesa and virglrenderer to Metal.
- **Tablet:** no virtual machine. The image's programs run directly on the tablet's processor and kernel.

## Safety

- **PC:** writing the USB stick erases it, and installing to the internal disk has [its own guide](docs/INSTALL-INTERNAL.en.md). Changing the firmware of a Chromebook can leave it unable to start. The image removes the known firmware updaters; [what is blocked, and what is still open](docs/SAFETY.en.md).
- **Browser:** the server answers only on your own computer (127.0.0.1). Google's file and the saved desktop stay in the browser's private storage, and nothing is uploaded. Android's SELinux protection only logs there and does not block, so do not enter anything important in it. What you change on the desktop is not kept.
- **Mac:** the virtual disk is a plain file, and its keys are kept by software. FileVault is what protects it on a lost Mac. A machine paused by closing its window keeps its memory, keys included, for up to 30 minutes. [More](mac/README.md#safety-and-privacy)
- **Tablet:** no root and no unlocked bootloader.

## FAQ

**Which one should I try first?** The browser: it does not touch your disks or firmware. The PC module is for a machine you want to run Googlebook OS on for real.

**Will it run on my PC?** Only one model has been tested by us. [Other x86-64 computers](docs/PC.en.md#other-x86-64-computers-experimental-v02) are experimental; the [compatibility page](docs/COMPATIBILITY.en.md) lists the oldest processors that can work, and reports from other machines help most.

**Where does the operating system come from?** From Google's own download server, to your computer. This repo has scripts, patches and documents, and no Google files.

**Does the browser version have internet, sound or a keyboard?** Not yet. The mouse works. The tablet version has no sound yet either.

**When can I get the tablet app?** There is no date.

## Which directory belongs to which module

<a id="repo-layout"></a>

| Module | Directories |
|---|---|
| PC | `install/`, `base/`, `builder/`, `profiles/`, `tools/`, `tests/` ([what each one holds](docs/PC.en.md#repo-layout)) |
| Browser | [`web/`](web/README.md), `tests/web/` |
| Mac | [`mac/`](mac/README.md), `tests/mac/` |
| Tablet | [`tablet/`](tablet/README.md): only its page, the code is not in this repo yet |
| All | `docs/`, `showcase/` (pictures and clips, and the scripts that made them) |

## Contributing

Reports from other machines, bug reports and merge requests go to [GitLab](https://gitlab.com/aa22396584/googlebook-anywhere). The [GitHub copy](https://github.com/akari-sora/googlebook-anywhere) is a read-only mirror. Start with the [contributing guide](docs/CONTRIBUTING.en.md).

## License

GPL-3.0-or-later, Copyright 2026 ImL1s ([full text](LICENSE)). Exceptions: some files under `tools/minigbm/` ([list](docs/PC.en.md#license)), and `web/` and `mac/`, where files that derive from other projects keep those projects' licenses (lists: [web](web/LICENSES.md), [mac](mac/LICENSES.md)). The browser module stands on [unkernel](https://github.com/pithings/unkernel) by Pooya Parsa and [wasmdroid](https://github.com/Aditya1404Sal/wasmdroid) by Aditya Salunkhe. The letters in our pictures are drawn from fonts under the SIL Open Font License.

Googlebook, Android and Chrome are names of Google products. This project is not connected with Google.
