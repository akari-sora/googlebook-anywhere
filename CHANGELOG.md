# Changelog

What changed in the project as a whole, newest first. Changes of the PC installer, version by version: [release notes](docs/RELEASE-NOTES.md) and [earlier versions](docs/RELEASE-HISTORY.md).

## 2026-12-31

- **Tablet module: the first test version, 0.1.0.** Googlebook OS as an app on an Android tablet, beside the tablet's own Android. The app downloads the recovery image from Google itself; it contains no file from that image. So far this package has run on an emulator only; private test builds of the same source ran on one Galaxy Tab S9 (`tablet/README.md` says what was tried).
  - Do not sign in with an account that matters to you. Treat the apps inside as not separated from each other: the project's owner approved our repair of the separation, and it has had no independent review.
  - How to install, update and remove it, and what does not work yet: [tablet/README.md](tablet/README.md)
  - The source code of the app is in [`tablet/`](tablet/README.md#source-code-and-licences) now.

## 2026-12-31

- **Mac module v0.2.0.** Two repairs by [YeiSimon](https://github.com/YeiSimon) ([pull request 1](https://github.com/akari-sora/googlebook-anywhere/pull/1)), thank you:
  - Apps that draw video frames themselves no longer end because of it. This was seen on the introduction page of Magic Pointer.
  - Keyboard and mouse stay connected when Android's screen goes dark. The machine is paused while the Mac sleeps and goes on with the right time afterwards.

  Our own addition: the video repair now covers every width. As sent, it refused about half of them, 720 x 1280 among them.

  **To update:** run `git pull`, shut the machine down (Shut Down and Quit), then run `mac/setup.sh` again. Your own disk stays as it is, and with it the older Android side: the pause during sleep works with it, the video repair and the connected keyboard and mouse need a new disk. `setup.sh` says how to make one; that erases everything you did in Android. The version of 23 December had no number, it counts as 0.1.0. [mac/README.md](mac/README.md)
- **Tablet module: still nothing to download.** Apps inside it are not separated from each other yet. A repair is written and in our tests; a first test version comes out when they all pass. The project's owner has approved the repair; nobody independent has checked it. [tablet/README.md](tablet/README.md)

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
