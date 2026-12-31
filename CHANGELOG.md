# Changelog

What changed in the project as a whole, newest first. Changes of the PC installer, version by version: [release notes](docs/RELEASE-NOTES.md) and [earlier versions](docs/RELEASE-HISTORY.md).

## 2026-12-31

- **Mac module: video, sleep, keyboard and mouse.** Apps that draw a video as a texture no longer end, as Magic Pointer did on its first page. The machine pauses when the Mac goes to sleep, and goes on with the right time when the Mac wakes. Keyboard and mouse still work after Android's screen has gone dark. By [YeiSimon](https://github.com/YeiSimon), in [pull request 1](https://github.com/akari-sora/googlebook-anywhere/pull/1). Run `git pull` and `mac/setup.sh` again. That brings the part about sleep. The other two are in the Android side, and your virtual disk keeps the one it has: `setup.sh` says how to make a new disk, **which erases everything you did in that Android**. [mac/README.md](mac/README.md)

## 2026-12-25

- **PC installer v0.3.8.** Repairs a fault that can freeze the whole computer (`generic-x86`, `rog-ally` and `amd-hx370` images of v0.2.0 to v0.3.7). The fault is in the image: run `git pull`, build the image again and update the system. [Release notes](docs/RELEASE-NOTES.md)

## 2026-12-24

- **PC installer v0.3.7.** An update keeps the boot entries that you or another system added, and a power cut during an update does less harm. In images built with it, Android no longer shows USB sticks, SD cards or a second NVMe disk. Update the tools first (`git pull`, and make the installer stick again), then the system. [Release notes](docs/RELEASE-NOTES.md)

## 2026-12-23

- **New: the browser module.** Googlebook OS (arm64 edition) runs in one Chrome tab, from the recovery file you choose. It opens [from a web address](https://akari-sora.github.io/gbos-web/), with nothing to install; [web/README.md](web/README.md) says how, and [web/BUILD.md](web/BUILD.md) how to build and run it yourself.
- **New: the Mac module.** Googlebook OS (arm64 edition) runs in a virtual machine, in a window of its own, on a Mac with Apple silicon. `mac/setup.sh` builds the app on your Mac, from Google's file and open source parts; there is no finished app to download. [mac/README.md](mac/README.md)
- **New: a website** that shows all of it: [akari-sora.github.io/googlebook-anywhere](https://akari-sora.github.io/googlebook-anywhere/).
- **New: a page for the tablet module.** The app is still in development, with nothing to download yet. [tablet/README.md](tablet/README.md)
- **The pages come in four languages:** English, 繁體中文, 简体中文 and 日本語.
- **All measured times have their own page,** with conditions and every run. [docs/BENCHMARKS.md](docs/BENCHMARKS.md)
- **A shorter front page,** ordered by the ways in: open a web page, run it on a Mac, install an app, install on a computer. The PC manual is now [docs/PC.en.md](docs/PC.en.md).
