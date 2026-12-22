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
- Docker, to build our three parts from source. No release holds them yet, so this step cannot be skipped today.
- Free disk space: about 15 GB for the build and 9 GB for the downloads, 7.7 GB of it Google's recovery file.

```sh
git clone https://gitlab.com/aa22396584/googlebook-anywhere.git
cd googlebook-anywhere
web/run.sh --build --download-recovery
```

1. Open the address it prints in Chrome, on the same computer.
2. Choose the recovery file in the page. The page reads it once, which needs 8 GB of free disk space, and keeps the parts it needs (3.4 GB) in the browser.
3. Wait for the desktop. Ctrl-C in the terminal ends the server.

![First visit at 10 times the speed: the page reads the recovery file, Android starts, and the desktop appears](../showcase/browser-first.webp)

First visit at 10 times the speed; the clock shows real time and starts when the file is chosen. [Full video](../showcase/browser-first.mp4)

If you already have the file, use `--recovery` instead of the download. It is checked, and never copied:

```sh
web/run.sh --build --recovery <recovery.zip>
```

## Come back to a running desktop

Add `&snap=1` to the end of the address before you open it. When the desktop is up and nothing on it moves any more, open the browser's developer console and run:

```js
await android.save()
```

The next visit to the same address goes on from there. Two things to know:

- Give the desktop time to settle first; we waited about three minutes. If something is still moving, the save stops with "the screen did not stay still". Just run it again later.
- Without a save, every visit starts from the beginning, and what you did before is gone.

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

Tested by us with recovery build 16560795 in Chromium 159 on Macs with an Apple M6. Not tested: Windows, Linux as the computer that shows the page, other browsers, other processors.

## Measured results

| What was measured | This project | wasmdroid | Runs |
|---|---|---|---|
| Return visit: until the first picture | **0.51 s** | 1.06 s | 10 rounds, taking turns |
| First visit: until the home screen program is in front | 41.2 s, **slower** | 30.5 s | 5 rounds, taking turns |

![Return visit side by side: this project shows its desktop after about half a second, wasmdroid its phone after about one second](../showcase/browser-race.webp)

Real time, two separate runs on the same computer. [Full video](../showcase/browser-race.mp4)

- **The systems differ.** Ours is the official desktop image at 1920x1080 with 8 virtual processors; [wasmdroid](https://github.com/Aditya1404Sal/wasmdroid) runs LineageOS on a phone screen with 4 (8 for the first-visit rounds).
- **The first visit is slower than wasmdroid's.** The time starts with the image already read into the browser, and ends when the same script in both systems sees the home screen program in front. The icons follow later: in the recording above, about 20 s later.
- wasmdroid can also start a first visit from a finished saved phone that it downloads. We cannot offer that, because it would contain Google's code.
- Medians, one Mac with an Apple M6, headless Chromium, all files on the same computer and already in its file cache. The return visit was measured before our last speed-up of it.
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
| `bench/` | The benchmarks above |
| `tools/` | Puts the vendor partition into the right order |

The tests need no network, Docker or browser:

```sh
bash tests/web/run-sh-test.sh
node --no-warnings tests/web/page-test.mjs
```

## License and thanks

There is no single license for this directory: each file keeps the license of the work it derives from and says so in its first lines. The full list is in [LICENSES.md](LICENSES.md), the notices for the built files are in [NOTICES.txt](NOTICES.txt).

This module stands on [unkernel](https://github.com/pithings/unkernel) by Pooya Parsa and [wasmdroid](https://github.com/Aditya1404Sal/wasmdroid) by Aditya Salunkhe. Without their work it would not exist.
