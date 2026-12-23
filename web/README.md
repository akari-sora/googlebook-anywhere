# Browser module: Googlebook OS in a browser tab

**English** · [繁體中文](README.zh-TW.md) · [简体中文](README.zh-CN.md) · [日本語](README.ja.md)

Google's official Googlebook OS (arm64 edition) inside one Chrome tab, started from the recovery file you download. Part of [Googlebook Anywhere](../README.md).

[![Real time: a saved desktop comes back, then Settings and Files open](../showcase/browser-return.webp)](../showcase/browser-return.mp4)

A later visit, in real time. [Video, 1080p](../showcase/browser-return.mp4)

> This is not an official Google project. The repo contains no Google files: you download the official image from Google, and it stays on your computer.
>
> **Google's terms for the image.** Google's [download page](https://developers.google.com/googlebook) says: "Recovery image files are provided solely for use on your personal or organization-managed Googlebook devices and may not be disassembled, decompiled, reverse engineered, modified, or redistributed except as expressly permitted by the license terms accompanying your device." This project contains no Google file and has no permission from Google. Read the terms and decide for yourself whether you may use the image this way.

## Quick start

You need macOS or Linux, Chrome, git, curl, Node.js 24 or later, and Docker. Free disk space: 15 GB for the build, 9 GB for the downloads and 11 GB for the browser. The first build took us 26 to 40 minutes.

```sh
git clone https://gitlab.com/aa22396584/googlebook-anywhere.git
cd googlebook-anywhere
web/run.sh --build --download-recovery
```

1. Open the address it prints in Chrome, on the same computer.
2. Choose the recovery file in the page. The page reads it once.
3. Wait until the line under the picture says **Ready**, about 75 seconds on an Apple M6. Clicks count only after it.
4. Leave the desktop alone for about two more minutes, [just once](#later-visits). Apps then open faster on every later visit.

Ctrl-C in the terminal ends the server. If you already have the recovery file, use it instead of the download:

```sh
web/run.sh --build --recovery <recovery.zip>
```

[![First visit at 10 times the speed: the page reads the recovery file, Android starts, and the desktop appears](../showcase/browser-first.webp)](../showcase/browser-first.mp4)

First visit at 10 times the speed. [Video](../showcase/browser-first.mp4)

## What works, and what does not

| | State |
|---|---|
| Desktop, windows, taskbar | Works |
| Mouse | Works |
| Touch | Implemented, not tested |
| Settings and Files | Open in 3.7 and 3.6 s after the second save, in 11 to 25 s before it |
| Internet, sound, keyboard | Not there yet |
| Setup wizard | Skipped by the address `run.sh` prints |
| Files and settings after closing the tab | Not kept |

- **Tested by us:** the page in Chrome 159 on Macs with an Apple M6, the build on a Linux computer (arm64), recovery build 16560795.
- **Not tested:** the page on Linux, on Windows, in other browsers or on other processors, and the build on macOS or x86-64.

## How fast

On a later visit, the saved desktop is on screen after **0.31 s** and answers a command after **0.54 s**. That is from the second save, on an Apple M6. For [wasmdroid](https://github.com/Aditya1404Sal/wasmdroid) with its phone system we measured 1.06 s and 1.45 s. Our first visit is clearly slower than wasmdroid's. All conditions and every run: [docs/BENCHMARKS.md](../docs/BENCHMARKS.md#browser).

## Later visits

The first start happens once. The page then saves the started desktop in the browser, before you have touched anything, and every later visit begins there.

![The page on a later visit: the saved desktop, below it the line that says what you change is not kept, and the two buttons that delete it](../showcase/browser-saved.webp)

**The second save.** After the first start, Android still has work to finish. When it is done, the page saves a second time, and apps open faster from then on. The line under the picture asks you to wait: about two minutes on an Apple M6. Keep the tab in front, and do not click on the desktop. A click ends the wait, and the next visit tries again.

- **What you change on the desktop is not kept.** The next visit starts from the same saved desktop.
- The saved desktop is not encrypted. It stays in this browser, on this computer.
- To do without it, clear the box beside the file chooser. Every visit then takes about a minute to start.
- The buttons under the picture delete the saved desktop, or your image together with it.
- After an update of Chrome or of this page, the first start happens once more.
- When a saved desktop does not start twice in a row, or the disk is too slow to save it, the page says so and stops saving. **Try again** turns saving on again.

## Options

| Option | What it does |
|---|---|
| `--build` | Builds the kernel, the renderer and the boot image from source in a Docker container. A second run uses what is already built. |
| `--recovery FILE` | Checks that the file is the one this was tested with. |
| `--download-recovery` | Downloads that file from Google first (7.7 GB). Run it again to continue after an interruption. |
| `--port N` | Another port than 8498. |
| `--check` | Gets and checks everything, but does not start the server. |

The cache is `~/.cache/googlebook-web`; `GBOS_WEB_CACHE` moves it.

## Disk space and memory

- **Build:** about 15 GB. Docker builds our three parts from source, because no release holds them yet.
- **Downloads:** about 9 GB, 7.7 GB of it Google's recovery file. A file given with `--recovery` is checked, and never copied.
- **Browser:** 11 GB, up to 8 GB for your image and up to 3 GB for the started desktop. The page keeps only the 3.4 GB of the image it needs. If there is no room for the second save, the first one stays.
- **Memory:** about 4.4 GB of free memory.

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
| `kernel/` | Patches for unkernel and Linux, and the build script |
| `guest/` | Our boot image: the first program and the start-up files |
| `source/` | List of the source code behind the files we build, and the script that packs it into one archive |
| `bench/` | The benchmark, the result of every run, and the tests of saving |
| `tools/` | Puts the vendor partition into the right order |

The tests need no network, Docker or browser. The last one takes checks out of a copy, one at a time, and fails if no test notices:

```sh
bash tests/web/run-sh-test.sh
bash tests/web/source-test.sh      # Linux only
node --no-warnings tests/web/page-test.mjs
node --no-warnings web/bench/snap-limit-test.mjs
node --no-warnings web/bench/snap-sum-test.mjs
python3 -I tests/web/mutate.py
```

## License and thanks

This directory has more than one license; the table is in [LICENSES.md](LICENSES.md). Our own code is GPL-3.0-or-later, like the rest of the repo: the page, `run.sh`, `build.sh`, the benchmark and our own programs in the boot image. The two scripts that control the builds of the kernel and the renderer are GPL-2.0-or-later, because they belong to the source of those GPL-2.0 works. What derives from unkernel, wasmdroid, Linux and virglrenderer keeps the licenses of those projects. The built kernel as a whole is GPL-2.0-only. The notices for the built files are in [NOTICES.txt](NOTICES.txt). `web/build.sh source OUT` packs the complete source of the built files into one archive of about 370 MB in the folder `OUT`; it needs Docker and a git checkout without uncommitted changes in `web/`.

This module stands on [unkernel](https://github.com/pithings/unkernel) by Pooya Parsa and [wasmdroid](https://github.com/Aditya1404Sal/wasmdroid) by Aditya Salunkhe. Without their work it would not exist.
