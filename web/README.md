# Browser module: Googlebook OS in a browser tab

**English** · [繁體中文](README.zh-TW.md) · [简体中文](README.zh-CN.md) · [日本語](README.ja.md)

Boots Google's official Googlebook OS (arm64 edition) inside one Chrome tab, from the recovery file you download. Part of [Googlebook Anywhere](../README.md).

![Real time: a saved desktop comes back, then Settings and Files open](../showcase/browser-return.webp)

Real time: a later visit starts from the saved desktop, which had been left alone once as described [below](#come-back-to-the-started-desktop); then Settings and Files open. [Full video, 1080p](../showcase/browser-return.mp4)

> This is not an official Google project. The repo contains no Google files: you download the official image from Google, and it stays on your computer.
>
> **Google's terms for the image.** Google's [download page](https://developers.google.com/googlebook) says: "Recovery image files are provided solely for use on your personal or organization-managed Googlebook devices and may not be disassembled, decompiled, reverse engineered, modified, or redistributed except as expressly permitted by the license terms accompanying your device." This project contains no Google file and has no permission from Google. Read the terms and decide for yourself whether you may use the image this way.

## Quick start

You need:

- macOS or Linux, as a normal user, and Chrome.
- git, curl and Node.js 24 or later.
- Docker, to build our three parts from source. No release holds them yet, so this step cannot be skipped today. The first build took us 26 to 40 minutes.
- Free disk space: about 15 GB for the build and 9 GB for the downloads, 7.7 GB of it Google's recovery file.
- For the browser: another 11 GB of free disk space, up to 8 GB for your image and up to 3 GB for the started desktop, and about 4.4 GB of free memory. If there is no room for the second save, the first one stays.

Tested so far: the build on a Linux computer (arm64), and the page in Chrome 159 on Macs with Apple silicon. Not tested: the build on macOS or x86-64, and the page on Linux, on Windows or in other browsers.

```sh
git clone https://gitlab.com/aa22396584/googlebook-anywhere.git
cd googlebook-anywhere
web/run.sh --build --download-recovery
```

1. Open the address it prints in Chrome, on the same computer.
2. Choose the recovery file in the page. The page reads it once, and keeps the parts it needs (3.4 GB) in the browser.
3. Wait until the line under the picture says **Ready**. The first start takes about 75 seconds on an Apple M6, and clicks count only after it.
4. Leave the desktop alone for about two more minutes, just once. Apps then open faster on every later visit. Ctrl-C in the terminal ends the server.

![First visit at 10 times the speed: the page reads the recovery file, Android starts, and the desktop appears](../showcase/browser-first.webp)

First visit at 10 times the speed. [Full video](../showcase/browser-first.mp4)

If you already have the file, use `--recovery` instead of the download. It is checked, and never copied:

```sh
web/run.sh --build --recovery <recovery.zip>
```

## Come back to the started desktop

The first start happens once. When the desktop is ready, the page saves it in the browser, before you have touched anything. Every later visit starts from that saved desktop.

**Leave it alone for about two more minutes, just once.** Android is still finishing the work of its first start then. When it is done, the page saves the desktop a second time, and apps open faster on every later visit. Until then, the line under the picture asks you to wait. Keep the tab in front, and do not click on the desktop: a click ends the wait, and the next visit tries again. The two minutes are from an Apple M6.

![The page on a later visit: the saved desktop, below it the line that says what you change is not kept, and the two buttons that delete it](../showcase/browser-saved.webp)

- **What you change on the desktop is not kept.** The next visit starts from the same saved desktop again.
- The saved desktop is not encrypted. It stays in this browser, on this computer.
- To do without it, clear the box beside the file chooser. Then every visit starts from the beginning, which takes about a minute.
- The buttons under the picture delete the saved desktop, or your image together with it.
- After an update of Chrome or of this page, the first start happens once more, and the page saves a new desktop.
- When a saved desktop does not start twice in a row, or the disk is too slow to save it, the page starts from the beginning on every visit and says so. **Try again** turns saving on again.

## Options

| Option | What it does |
|---|---|
| `--build` | Builds the kernel, the renderer and the boot image from source in a Docker container. A second run uses what is already built. |
| `--recovery FILE` | Checks that the file is the one this was tested with. |
| `--download-recovery` | Downloads that file from Google first (7.7 GB). Run it again to continue after an interruption. |
| `--port N` | Another port than 8498. |
| `--check` | Gets and checks everything, but does not start the server. |

The cache is `~/.cache/googlebook-web`; `GBOS_WEB_CACHE` moves it.

## What works, and what does not

| | State |
|---|---|
| Desktop, windows, taskbar | Works |
| Mouse and touch | Mouse tested by us; touch is implemented, not tested |
| Opening apps | Settings and Files tested by us. After the second save, the complete window is there 3.7 s (Settings) and 3.6 s (Files) after the click; before that, it takes 11 to 25 s |
| Setup wizard | Skipped by the address `run.sh` prints |
| Internet, sound, keyboard | Not there yet |
| Files and settings after closing the tab | Not kept: every visit starts from the same desktop |

Tested by us with recovery build 16560795 in Chrome 159 on Macs with an Apple M6. Not tested: Linux, Windows, other browsers and other processors.

## Measured results

| What was measured | This project | wasmdroid | Runs |
|---|---|---|---|
| Return visit: until the first picture | **0.31 s** | 1.06 s | 10 each |
| Return visit: until the restored system answers a command | **0.54 s** | 1.45 s | the same 10 |

![Return visit side by side: this project shows its desktop after 0.31 s, wasmdroid its phone after 1.06 s](../showcase/browser-race.webp)

Real time, two separate runs on the same computer, for each project the one nearest to its median: 0.31 s and 1.06 s. [Full video](../showcase/browser-race.mp4)

- **The systems differ.** Ours is the official desktop image at 1920x1080 with 8 virtual processors; [wasmdroid](https://github.com/Aditya1404Sal/wasmdroid) runs LineageOS on a phone screen with 4.
- **The first picture is the whole desktop**, with the taskbar, the icons and the calendar card; only the clock still shows the time when it was saved. It appears 3.4 times as fast as wasmdroid's (medians: 314.5 and 1064.5 ms).
- **Our first visit is clearly slower** than wasmdroid's when both start their system from zero, and before that ours has to read Google's file once. wasmdroid's normal first visit loads a finished saved phone from its server. We cannot offer that, because it would contain Google's code. Counted numbers will follow; they will run until the icons are drawn and a click gets an answer.
- **Conditions:** medians from one Mac with an Apple M6, headless Chromium 159, the two projects taking turns, both read from the same computer with the files already in its cache, the screen sampled every 50 ms. Our desktop was the page's own second save, as described above; from the first save, the answer takes about twice as long. Version: commit `6de22d8`.
- **Memory:** at its peak, the whole browser took 4.4 GB with ours. With wasmdroid it varied between 3.9 and 4.7 GB, in two series of 10 runs on the same day, with the same version and settings; we do not know why.
- **Opening apps** was counted separately, for the table further up: one click 1.5 s after the first picture, nothing recorded, and the time runs until the last change in the window. The times after the second save are medians of 8 visits each, two from each of four saved desktops; the ranges are 3.5 to 4.6 s (Settings) and 2.7 to 4.7 s (Files). For the time before it there is only the range of all visits, because they differ a lot. The clip at the top is one visit that was recorded, and takes a little longer. [Every run](bench/results/2026-12-23-app-times.json)
- Every run, the noise check (this project against itself) and the checksums of the files used are in [`bench/results/`](bench/results/2026-12-23-return-visit.json).
- The rules, written before the counted runs, and the one change made to them later are at the top of [`bench/ab.mjs`](bench/ab.mjs).

## How it works

1. `run.sh` fetches or builds the open parts, checks each one by SHA-256 against [`inputs.tsv`](inputs.tsv), and serves the page on 127.0.0.1.
2. The page unpacks three partitions from Google's file (system, system_ext and product) into the browser's private storage. They stay unchanged and are only read. From a fourth, system_b, it keeps the apps' precompiled code and leaves out the large AI model files.
3. [unkernel](https://github.com/pithings/unkernel) runs Linux and an arm64 processor as WebAssembly. Our small boot image starts Android's own first program from the official partitions. On the first visit the image's own tools also compile the SELinux policy, and the browser keeps the result.
4. The part of the system that belongs to the hardware comes from LineageOS's image for virtual machines, in wasmdroid's release.
5. Android draws through virglrenderer and WebGL 2 on your graphics card.
6. After the first start, the page writes the memory and the picture data of the running machine to the browser's storage, and once more when Android has nothing left to do. The next visit loads them instead of booting.

## Safety and privacy

- The server listens on 127.0.0.1 only and answers no other address. Nothing is uploaded.
- Google's partitions and the saved desktop stay in this browser's private storage. The saved desktop is not encrypted. The buttons under the picture delete them.
- Android's SELinux protection only logs in this module and does not block. Do not enter anything important in it.

## Files and tests

| Path | Contents |
|---|---|
| `run.sh`, `build.sh`, `inputs.tsv` | Start, build from source, and the list of inputs with their SHA-256 |
| `page/` | The page and its local server |
| `site/` | The same page as plain files for a web address, without a server of its own: `build.sh vendor`, then `build.sh site` |
| `kernel/` | Patches for unkernel and Linux, and the build script |
| `guest/` | Our boot image: the first program and the start-up files |
| `source/` | List of the source code behind the files we build, and the script that packs it into one archive |
| `bench/` | The benchmark above, the result of every run, and the tests of saving |
| `tools/` | Puts the vendor partition into the right order |

The tests need no network, Docker or browser. The last one takes checks out of a copy, one at a time, and fails if no test notices:

```sh
bash tests/web/run-sh-test.sh
bash tests/web/source-test.sh      # Linux only
node --no-warnings tests/web/page-test.mjs
node --no-warnings tests/web/site-test.mjs
node --no-warnings web/bench/snap-limit-test.mjs
node --no-warnings web/bench/snap-sum-test.mjs
python3 -I tests/web/mutate.py
```

## License and thanks

This directory has more than one license; the table is in [LICENSES.md](LICENSES.md). Our own code is GPL-3.0-or-later, like the rest of the repo: the page, `run.sh`, `build.sh`, the benchmark and our own programs in the boot image. The two scripts that control the builds of the kernel and the renderer are GPL-2.0-or-later, because they belong to the source of those GPL-2.0 works. What derives from unkernel, wasmdroid, Linux and virglrenderer keeps the licenses of those projects. The built kernel as a whole is GPL-2.0-only. The notices for the built files are in [NOTICES.txt](NOTICES.txt). `web/build.sh source OUT` packs the complete source of the built files into one archive of about 370 MB in the folder `OUT`; it needs Docker and a git checkout without uncommitted changes in `web/`.

This module stands on [unkernel](https://github.com/pithings/unkernel) by Pooya Parsa and [wasmdroid](https://github.com/Aditya1404Sal/wasmdroid) by Aditya Salunkhe. Without their work it would not exist.
