# ![Googlebook Anywhere](showcase/hero.svg)

Google's official **Googlebook OS**, the desktop edition of Android 17, on machines it was not made for: a PC, a browser tab and, still in development, an Android tablet.

**English** · [繁體中文](README.zh-TW.md) · [简体中文](README.zh-CN.md) · [日本語](README.ja.md)

![Googlebook OS in a browser tab, in real time: a saved machine is on screen half a second after the page opens, then Settings and Files are opened](showcase/browser-return.webp)

Real time, in a browser tab: a saved machine comes back, then Settings and Files open. [Full video, 1080p](showcase/browser-return.mp4)

> This is not an official Google project. The repo contains no Google files: you download the official image from Google yourself, or a script does it on your computer, and everything is built and kept on your side.

## Three ways to run it

| PC | Browser | Tablet |
|---|---|---|
| ![Welcome screen on an Acer Chromebook Spin 714](showcase/module-pc.webp) | ![Desktop in a browser tab](showcase/module-browser.webp) | ![Files window on an Android tablet](showcase/module-tablet.webp) |
| **Released, v0.3.5** | **New** | **In development, no download yet** |
| Boots an x86-64 computer from a USB stick or from the internal disk. | Boots the arm64 edition inside one browser tab, from the image file you choose. | Runs the arm64 edition as an app beside the tablet's own Android. No root, no unlocked bootloader. |
| Tested by us on one Acer Chromebook Spin 714 (KANO), an engineering sample. | Tested by us on one Mac with Apple silicon, in Chromium. | Tested by us on one Galaxy Tab S9. |
| [Quick start](#pc) · [Manual](docs/PC.en.md) | [Quick start](#browser) · [More](web/README.md) | [What works so far](#tablet) |

## Quick start

### PC

You need a Linux x86-64 computer (or Windows with WSL2, or macOS with Docker), 80 GB of free disk space and a USB stick. The download is 7.7 GB; the build takes 10 to 30 minutes.

```sh
git clone https://gitlab.com/aa22396584/googlebook-anywhere.git
cd googlebook-anywhere
install/install.sh --work ~/gbos-work
sudo install/write-usb.sh ~/gbos-work/build/image/googlebook-kano.img /dev/disk/by-id/usb-<your-stick>
```

The last line erases the stick. A Spin 714 first needs [UEFI firmware](docs/FIRMWARE.en.md), a step that can brick the machine. For another PC, read [Other x86-64 computers](docs/PC.en.md#other-x86-64-computers-experimental-v02) first: that profile is experimental.

| Real hardware (KANO), welcome screen | Real hardware (KANO), setup | QEMU, `generic-x86` profile |
|---|---|---|
| ![Welcome screen on KANO hardware](docs/images/kano-welcome.png) | ![Setup wizard on KANO hardware](docs/images/kano-setup.png) | ![Welcome screen of the generic-x86 image in QEMU](docs/images/generic-x86-qemu.png) |

- Downloads and release notes: [GitLab Releases](https://gitlab.com/aa22396584/googlebook-anywhere/-/releases) (current version: [release notes](docs/RELEASE-NOTES.md), earlier versions: [history](docs/RELEASE-HISTORY.md))
- The full manual used to be this page and is now [docs/PC.en.md](docs/PC.en.md): <a id="at-a-glance"></a>[at a glance](docs/PC.en.md#at-a-glance) · <a id="screenshots"></a>[screenshots](docs/PC.en.md#screenshots) · <a id="status-kano-hardware"></a>[status on hardware](docs/PC.en.md#status-kano-hardware) · <a id="installation"></a><a id="1-switch-to-uefi-firmware-once"></a><a id="2-build-the-image-on-your-computer-about-1030-minutes-not-counting-the-77-gb-download"></a><a id="3-write-the-usb-stick-and-boot"></a><a id="4-install-to-the-kano-internal-disk-installer-stick"></a>[installation](docs/PC.en.md#installation) · <a id="other-x86-64-computers-experimental-v02"></a>[other x86-64 computers](docs/PC.en.md#other-x86-64-computers-experimental-v02) · <a id="report-your-machine"></a>[report your machine](docs/PC.en.md#report-your-machine) · <a id="documentation"></a>[all documents](docs/PC.en.md#documentation) · <a id="developers"></a>[developers](docs/PC.en.md#developers)

### Browser

You need macOS or Linux, Chrome, git, curl, Node.js 24 or later, and Docker, which builds our three parts from source because no release holds them yet. Plan for about 15 GB of disk for the build and 9 GB for the downloads; Google's file alone is 7.7 GB.

```sh
git clone https://gitlab.com/aa22396584/googlebook-anywhere.git
cd googlebook-anywhere
web/run.sh --build --download-recovery
```

Open the address it prints in Chrome on the same computer, and choose the recovery file in the page. How to keep a running desktop for the next visit, all options and the limits: [web/README.md](web/README.md).

### Tablet

There is nothing to download yet. An app starts the programs of the official arm64 image as ordinary processes and draws their screen in its own window; the tablet's own Android keeps running underneath.

![Opening a page in Chrome on the tablet, before and after our changes, side by side at 4 times the speed: 41.5 s and 8.6 s](showcase/tablet-chrome.webp)

In development, no download yet. Until Chrome shows the page: 41.5 s before our changes, 8.6 s after them (4.8 times faster). Median of 3 runs each on one Galaxy Tab S9, 20 December 2026, while Android was not enforcing its limit on background processes. With that limit enforced, the app does not run reliably yet. [Full video](showcase/tablet-chrome.mp4)

## Measured results

| What was measured | This project | Compared with | Runs |
|---|---|---|---|
| Browser, return visit: until the first picture | **0.51 s** | 1.06 s, [wasmdroid](https://github.com/Aditya1404Sal/wasmdroid) | 10 rounds, taking turns |
| Browser, first visit: until the home screen program is in front | 41.2 s, **slower** | 30.5 s, wasmdroid | 5 rounds, taking turns |
| Tablet: until Chrome shows a page | **8.6 s** | 41.5 s, before our changes | 3 runs each |

![Return visit side by side: this project shows its desktop after about half a second, wasmdroid its phone after about one second](showcase/browser-race.webp)

Real time, two separate runs on the same computer. [Full video](showcase/browser-race.mp4)

- **The two browser projects run different systems.** Ours is the official desktop image at 1920x1080 with 8 virtual processors. wasmdroid runs LineageOS on a phone screen with 4. The numbers compare how fast a saved machine comes back, nothing else.
- **Our first visit is slower**, and it needs Google's file, which is read once. wasmdroid can also start from a finished saved phone that it downloads. We cannot offer that: it would contain Google's code.
- The browser numbers are medians from one Mac with an Apple M6, in headless Chromium, with every file already on the same computer. They were measured before our last speed-up of the return visit.
- What works on PC hardware, and how each point was checked, is in the [status table of the PC manual](docs/PC.en.md#status-kano-hardware).

## How it works

![Diagram: what comes from Google, from this project, from other open source projects and from your own machine, for the PC, the browser and the tablet](showcase/how-it-works.svg)

- **PC:** a script turns the official image into one that starts from UEFI, with a vendor partition for your model, and signs it with your own key.
- **Browser:** Linux and an arm64 processor run as WebAssembly. The official partitions stay unchanged and are only read. Drawing goes through WebGL to your graphics card.
- **Tablet:** no virtual machine. The image's programs run directly on the tablet's processor and kernel.

## Safety

- **PC:** writing the USB stick erases it, and installing to the internal disk has [its own guide](docs/INSTALL-INTERNAL.en.md). Changing the firmware of a Chromebook can leave it unable to start. The image removes the known firmware updaters; [what is blocked, and what is still open](docs/SAFETY.en.md).
- **Browser:** the server answers only on your own computer (127.0.0.1). Google's file and the saved desktop stay in the browser's private storage, and nothing is uploaded. Android's SELinux protection only logs there and does not block, so do not keep anything important in it.
- **Tablet:** no root and no unlocked bootloader.

## FAQ

**Which one should I try first?** The browser: it does not touch your disks or firmware. The PC module is for a machine you want to run Googlebook OS on for real.

**Will it run on my PC?** Only one model has been tested by us. [Other x86-64 computers](docs/PC.en.md#other-x86-64-computers-experimental-v02) are experimental; the [compatibility page](docs/COMPATIBILITY.en.md) lists the oldest processors that can work, and reports from other machines help most.

**Where does the operating system come from?** From Google's own download server, to your computer. This repo has scripts, patches and documents, and no Google files.

**Does the browser version have internet, sound or a keyboard?** Not yet. The mouse works.

**When can I get the tablet app?** There is no date.

## Which directory belongs to which module

<a id="repo-layout"></a>

| Module | Directories |
|---|---|
| PC | `install/`, `base/`, `builder/`, `profiles/`, `tools/`, `tests/` ([what each one holds](docs/PC.en.md#repo-layout)) |
| Browser | [`web/`](web/README.md), `tests/web/` |
| Tablet | not in this repo yet |
| All | `docs/`, `showcase/` (pictures and clips, and the scripts that made them) |

## Contributing

Reports from other machines, bug reports and merge requests go to [GitLab](https://gitlab.com/aa22396584/googlebook-anywhere). The [GitHub copy](https://github.com/akari-sora/googlebook-anywhere) is a read-only mirror. Start with the [contributing guide](docs/CONTRIBUTING.en.md).

## License

GPL-3.0-or-later, Copyright 2026 ImL1s ([full text](LICENSE)). Exceptions: some files under `tools/minigbm/` ([list](docs/PC.en.md#license)), and `web/`, where each file keeps the license of the work it derives from ([list](web/LICENSES.md)). The browser module stands on [unkernel](https://github.com/pithings/unkernel) by Pooya Parsa and [wasmdroid](https://github.com/Aditya1404Sal/wasmdroid) by Aditya Salunkhe. The letters in our pictures are drawn from fonts under the SIL Open Font License.

Googlebook, Android and Chrome are names of Google products. This project is not connected with Google.
