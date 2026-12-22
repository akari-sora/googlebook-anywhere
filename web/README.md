# Browser module: Googlebook OS in a browser tab

**English** · [繁體中文](README.zh-TW.md) · [简体中文](README.zh-CN.md) · [日本語](README.ja.md)

Boots Google's official Googlebook OS (arm64 edition) inside one Chrome tab, from the recovery file you download. Part of [Googlebook Anywhere](../README.md).

![Real time: a saved desktop comes back, then Settings and Files open](../showcase/browser-return.webp)

Real time: a saved desktop comes back, then Settings and Files open. [Full video, 1080p](../showcase/browser-return.mp4)

> This is not an official Google project. The repo contains no Google files: you download the official image from Google, and it stays on your computer.

## Quick start

You need:

- macOS or Linux, as a normal user, and Chrome.
- git, curl and Node.js 24 or later.
- Docker, to build our three parts from source. No release holds them yet, so this step cannot be skipped today. The first build took us 26 to 40 minutes.
- Free disk space: about 15 GB for the build and 9 GB for the downloads, 7.7 GB of it Google's recovery file.
- About 4.4 GB of free memory for the browser.

Tested so far: the build on a Linux computer (arm64), and the page in Chrome 159 on Macs with Apple silicon. Not tested: the build on macOS or x86-64, and the page on Linux, on Windows or in other browsers.

```sh
git clone https://gitlab.com/aa22396584/googlebook-anywhere.git
cd googlebook-anywhere
web/run.sh --build --download-recovery
```

1. Open the address it prints in Chrome, on the same computer.
2. Choose the recovery file in the page. The page reads it once, which needs 8 GB of free disk space, and keeps the parts it needs (3.4 GB) in the browser.
3. Wait for the desktop. Ctrl-C in the terminal ends the server.

![First visit at 10 times the speed: the page reads the recovery file, Android starts, and the desktop appears](../showcase/browser-first.webp)

First visit at 10 times the speed. [Full video](../showcase/browser-first.mp4)

If you already have the file, use `--recovery` instead of the download. It is checked, and never copied:

```sh
web/run.sh --build --recovery <recovery.zip>
```

## Come back to a running desktop

When nothing on the desktop moves any more, press **Save this desktop** under the picture. The next visit to the same address goes on from there.

![The page after a save: the desktop, below it the button "Save this desktop" and the size of what was saved](../showcase/browser-save.webp)

- Give the desktop time to settle first; we waited about three minutes. If something is still moving, the page says so: wait, then press again.
- The browser keeps one saved desktop, 2.5 to 2.9 GB in our runs; a new save replaces it. What you do after a save is kept only when you save again.
- Without a save, every visit starts from the beginning.
- To start afresh, open the address without `&snap=1`. That visit has no save button, and the saved desktop stays as it was.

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
| Opening apps | Settings and Files tested by us. Expect several seconds for each |
| Setup wizard | Skipped by the address `run.sh` prints |
| Internet, sound, keyboard | Not there yet |
| Files and settings after closing the tab | Only with a save, see above |

Tested by us with recovery build 16560795 in Chrome 159 on Macs with an Apple M6. Not tested: Linux, Windows, other browsers and other processors.

## Measured results

| What was measured | This project | wasmdroid | Runs |
|---|---|---|---|
| First use: import, start and save | clearly slower | faster | none yet |
| Return visit: until the first picture | **0.32 s** | 1.06 s | 10 each |
| Return visit: until the restored system answers a command | **0.56 s** | 1.46 s | the same 10 |

![Return visit side by side: this project shows its desktop after 0.32 s, wasmdroid its phone after 1.06 s](../showcase/browser-race.webp)

Real time, two separate runs on the same computer, for each project the one nearest to its median: 0.32 s and 1.06 s. [Full video](../showcase/browser-race.mp4)

- **The systems differ.** Ours is the official desktop image at 1920x1080 with 8 virtual processors; [wasmdroid](https://github.com/Aditya1404Sal/wasmdroid) runs LineageOS on a phone screen with 4.
- **The first picture is the whole desktop**, with the taskbar and the icons. It appears 3.4 times as fast as wasmdroid's (medians: 315.5 and 1065 ms).
- **Our first visit is clearly slower** than wasmdroid's when both start their system from zero, and before that ours has to read Google's file once. wasmdroid's normal first visit loads a finished saved phone from its server. We cannot offer that, because it would contain Google's code. Counted numbers will follow; they will run until the icons are drawn and a click gets an answer.
- **Conditions:** medians from one Mac with an Apple M6, headless Chromium 159, the two projects taking turns, both read from the same computer with the files already in its cache, the screen sampled every 50 ms. Our desktop was saved with the button, as described above. Version: commit `4b98708`.
- Every run, the noise check (this project against itself) and the checksums of the files used are in [`bench/results/`](bench/results/2026-12-23-return-visit.json).
- The rules, written before the counted runs, and the one change made to them later are at the top of [`bench/ab.mjs`](bench/ab.mjs).

## How it works

1. `run.sh` fetches or builds the open parts, checks each one by SHA-256 against [`inputs.tsv`](inputs.tsv), and serves the page on 127.0.0.1.
2. The page unpacks three partitions from Google's file (system, system_ext and product) into the browser's private storage. They stay unchanged and are only read. From a fourth, system_b, it keeps the apps' precompiled code and leaves out the large AI model files.
3. [unkernel](https://github.com/pithings/unkernel) runs Linux and an arm64 processor as WebAssembly. Our small boot image starts Android's own first program from the official partitions. On the first visit the image's own tools also compile the SELinux policy, and the browser keeps the result.
4. The part of the system that belongs to the hardware comes from LineageOS's image for virtual machines, in wasmdroid's release.
5. Android draws through virglrenderer and WebGL 2 on your graphics card.
6. A save writes the memory and the picture data of the running machine to the browser's storage. The next visit loads them instead of booting.

## Safety and privacy

- The server listens on 127.0.0.1 only and answers no other address. Nothing is uploaded.
- Google's partitions and the saved desktop stay in this browser's private storage. To delete them, clear the site data of `127.0.0.1` in Chrome.
- Android's SELinux protection only logs in this module and does not block. Do not keep anything important in it.

## Files and tests

| Path | Contents |
|---|---|
| `run.sh`, `build.sh`, `inputs.tsv` | Start, build from source, and the list of inputs with their SHA-256 |
| `page/` | The page and its local server |
| `kernel/` | Patches for unkernel and Linux, and the build script |
| `guest/` | Our boot image: the first program and the start-up files |
| `source/` | List of the source code behind the files we build, and the script that packs it into one archive |
| `bench/` | The benchmark above, and the result of every run |
| `tools/` | Puts the vendor partition into the right order |

The tests need no network, Docker or browser. The last one takes checks out of a copy, one at a time, and fails if no test notices:

```sh
bash tests/web/run-sh-test.sh
bash tests/web/source-test.sh      # Linux only
node --no-warnings tests/web/page-test.mjs
python3 -I tests/web/mutate.py
```

## License and thanks

This directory has more than one license; the table is in [LICENSES.md](LICENSES.md). Our page, build scripts and boot image programs are GPL-2.0-or-later; `run.sh` and the benchmark are GPL-3.0-or-later, like the rest of the repo. What derives from unkernel, wasmdroid, Linux and virglrenderer keeps the licenses of those projects. The notices for the built files are in [NOTICES.txt](NOTICES.txt). `web/build.sh source OUT` packs the complete source of the built files into one archive of about 370 MB in the folder `OUT`; it needs Docker and a git checkout without uncommitted changes in `web/`.

This module stands on [unkernel](https://github.com/pithings/unkernel) by Pooya Parsa and [wasmdroid](https://github.com/Aditya1404Sal/wasmdroid) by Aditya Salunkhe. Without their work it would not exist.
