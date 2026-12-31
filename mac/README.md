# Mac module: Googlebook OS in a window on a Mac

**English** · [繁體中文](README.zh-TW.md) · [简体中文](README.zh-CN.md) · [日本語](README.ja.md)

Runs Google's official Googlebook OS (arm64 edition) in a virtual machine on a Mac with Apple silicon, from the recovery file you download. Part of [Googlebook Anywhere](../README.md).

![The desktop of Googlebook OS in the virtual machine, with Settings and Files open, without an account](../showcase/module-mac.webp)

> This is not an official Google project. The repo contains no file from Google's recovery image: the system goes from Google's server straight to your computer.
>
> **Google's terms for the image.** Google's [download page](https://developers.google.com/googlebook) says: "Recovery image files are provided solely for use on your personal or organization-managed Googlebook devices and may not be disassembled, decompiled, reverse engineered, modified, or redistributed except as expressly permitted by the license terms accompanying your device." The page also says that downloading and using the software is subject to the [Google Terms of Service](https://policies.google.com/terms) and the [Google Privacy Policy](https://policies.google.com/privacy). This project contains no file from Google's recovery image and has no permission from Google. Read the terms and decide for yourself whether you may use the image this way.

**This module stands on [gbos-vm](https://github.com/skylartaylor/gbos-vm) by Skylar Taylor-Barrick**, an independent project that ran Googlebook OS on Macs before this module existed. Its image builder, its graphics path and the base of the app are used here. Ours are the faster start, keeping the machine ready after its window is closed, the current recovery build, and a build without Homebrew that checks every download.

## Quick start

You need:

- A Mac with Apple silicon. We ran it with 24 GB of memory; the virtual machine takes 4 GB by default.
- macOS 14 or later. **Built for macOS 14 or later, used only on macOS 27.0 (M6)** so far. On an M5 Ultra with macOS 27.2.1 we started it once, to test the network. Everything our programs use asks for macOS 14 at most. UTM.app also holds a library for Windows games (D3DMetal) that asks for 15.4; it was not loaded in the run we checked.
- Apple's Command Line Tools: `xcode-select --install`. No Homebrew and no sudo.
- About 35 GB of free disk space. The downloads are about 10.4 GB, 7.9 GB of it Google's recovery file.
- Android tools from Google: `setup.sh` downloads the Android NDK and adb. Read the [Android SDK licence agreement](https://developer.android.com/studio/terms) first; it applies to them.

```sh
git clone https://gitlab.com/aa22396584/googlebook-anywhere.git
cd googlebook-anywhere
mac/setup.sh --check
mac/setup.sh --download-recovery
```

The last line builds the app and its disk on your Mac, from Google's file and open source parts. QEMU with its libraries and the parts of Cuttlefish come ready-made ([how it works](#how-it-works)). It took us 8 to 12 minutes on an M5 Ultra, downloads included; expect more on a smaller Mac and with a slower connection. It ends with the line that opens the app:

```sh
open "$HOME/googlebook-mac/gbos-vm/work/host/Googlebook VM.app"
```

The very first start took 14 seconds until Android's setup appeared (M6, n=3, an earlier version of the app), because the disk and the programs are new to the Mac. Later starts are faster, see the measured results below. If you already have Google's file for build 17068098, use it instead of the download. It is only read. The files that the browser page and the PC use are other builds, and `setup.sh` does not take them:

```sh
mac/setup.sh --recovery <recovery.zip>
```

| Option | What it does |
|---|---|
| `--check` | Says what is missing on this Mac. Downloads nothing. |
| `--recovery FILE` | Uses your copy of Google's `recovery.zip`. |
| `--download-recovery` | Reads that file from Google. Only the parts that are needed are stored. |
| `GBOS_MAC_ROOT=DIR` | Another folder than `~/googlebook-mac`: a new or empty one, with a path of at most 43 bytes. Everything is built and kept there. |
| `GBOS_JOBS=N` | Compile jobs, 8 by default. |

Run it again after an interruption: it goes on where it stopped. After a `git pull`, run `mac/setup.sh` again: it builds what changed, and what is made from that. Your own disk is made once and never replaced, so Android on it stays the version you have; `setup.sh` tells you when the new one is newer. Your disk is the folder `gbos-vm/work/image`. To keep a copy, shut the VM down and copy that folder to a place outside `googlebook-mac`: `setup.sh` clears other folders in there before it builds them again. To remove everything, shut the VM down and delete the folder. The app's settings are kept by macOS: `defaults delete local.googlebook.viewer` removes them.

## Everyday use

- **Closing the window** locks Android if it has a PIN or a password, and pauses the machine. Opening the app again brings it back in about 0.2 seconds. It is kept for 30 minutes, or until macOS runs short of memory; then Android is shut down cleanly. Until then it keeps its memory. Settings has a switch for this.
- **When the Mac goes to sleep**, the machine is paused first. When the Mac wakes, it goes on and its clock is set again; with the window closed, it stays paused. So far this was tested with a stand-in for macOS's messages, not with a Mac that really slept.
- **When Android's screen goes dark**, its processor stays awake, so that keyboard and mouse can wake the screen. Nobody has reported a test of this in a running machine yet, and what it costs in battery was not measured.
- **Shut Down and Quit** in the app's menu ends Android at once.
- **Mouse:** click to capture it, Control-Option releases it. The Mac and Android do not share a clipboard.
- **Keys:** Command is a key of Android's own there: Command-C opens the calendar. Inside Android, copy and paste with Control-C and Control-V.
- **Window:** it has the shape of the guest's screen. Settings > Resolution applies to the next start.
- **Local network:** during Android's setup, macOS asks whether "Googlebook VM" may find devices on your local network. **The internet works without an answer**, also if your router answers DNS, as in most homes: on a Mac that uses its router for DNS (M5 Ultra, macOS 27.2.1), names and a web page worked 3 of 3 times while the question was open, and on our M6, which uses a DNS server on the internet, they worked too. [Apple describes this exception for DNS](https://developer.apple.com/documentation/technotes/tn3179-understanding-local-network-privacy). Other devices in your home network could not be reached meanwhile (0 of 12 attempts on the two Macs). **Not tested:** what happens after "Allow" or "Don't Allow". Expect Allow to open the devices in your home network to every Android app. You can change the answer in System Settings > Privacy & Security > Local Network.
- **When a start does not work:** if the kernel modules do not load, the app says so and starts once more in Android's own, slower way. If that ends early too, it does not try again. A message "Googlebook VM couldn't start" gives the reason and the path of the log, and the app closes when you click OK. A second start that hangs ends the same way after 4 minutes. The log is `serial.log` in the newest folder under `~/googlebook-mac/gbos-vm/work/logs/`. It is Android's own start log; read it before you pass it on.

## What works, and what does not

| | State |
|---|---|
| Setup, PIN, desktop, windows, apps | Works. Without an account, the widget of Google's Tips app on the desktop still showed its loading circle after 5 minutes; we do not know why |
| Graphics | OpenGL ES and Vulkan, drawn by the Mac's graphics chip. 60 pictures a second at most. A few WebGL pages can pick a wrong colour (flat shading) |
| Video | Apps that draw a video as a texture no longer end, as Magic Pointer did on its first page. YeiSimon checked that page by hand on a Mac with an M5 ([pull request 1](https://github.com/akari-sora/googlebook-anywhere/pull/1)); we have not tried it ourselves. By our calculation, a video 720 pixels wide, a common upright size from phones, still cannot be drawn this way |
| Sound, internet, keyboard, mouse | Works. The microphone was not tested |
| Bluetooth | Only a virtual radio, and only if the Android emulator is installed. Nothing real can be paired |
| Key storage | In software. There is no security chip, so nothing in Android can rely on hardware security, although Android itself calls this storage a "trusted environment" |
| Full screen | Works. If the guest's screen has another shape than the Mac's, there are bars |
| Settings > Battery | Says "Charging to 90%", because the VM reports a dock on mains power. It has no battery |
| Camera, fingerprint, sensors | Not there |
| The app on another Mac | Build it there. It has no signature of an Apple developer. Built on your own Mac it opens normally. If it carries the mark of a download, macOS does not open it: it says that Apple could not verify the app and offers only "Done" and "Move to Trash" |

Not tested or measured: any Mac other than the M6 with macOS 27.0 (apart from that one start on an M5 Ultra), the first start after a restart of the Mac, a Mac that really sleeps, whether the machine is running or paused, and building on anything smaller than an M5 Ultra. One pause of an hour worked, with an older version of the image.

## Measured results

| What was measured | This project | With our changes switched off | Runs |
|---|---|---|---|
| Cold start: from opening the app to the login screen | **2.75 s** (2.73 to 2.84) | 18.06 s (17.91 to 18.30) | 5 and 5 |
| Opening the app on a paused machine: to the lock screen | **0.20 s** (0.18 to 0.21) | 0.20 s: the changes are about the start only | 5 and 5 |
| The same after a pause of 45 seconds, and of 10 minutes | 0.19 s and 0.18 s | not measured | 5 and 1 |
| From there: PIN to desktop | 0.72 s (0.52 to 0.73) | not measured | 5 |

- **Conditions:** 23 December 2026, one Mac mini M6 with 24 GB of memory and macOS 27.0. The app as `setup.sh` builds it, with its own settings: 4 GB, 6 processors, the Mac's resolution (1920x1080). The app was built on an M5 Ultra and copied to the M6; its disk was made on the M6, with the same system files by hash. macOS opened the app, as after a double-click. Medians, with the range in brackets. A cold start is a real one, from off and without a saved state. The disk was set up before (setup done, PIN set) and started three times with these settings, and its files were in the Mac's cache. Both versions took turns: the same app, with and without the five switches below. A run would have been left out if macOS had packed or unpacked more than 100 MiB of memory during it; none was.
- **After these runs** the app changed once more: keys pressed together with Command, and the sentence in macOS's question about the local network. Measured again: 5.70 s for the first start of the newly copied app, then 2.70 to 2.75 s (n=3); opened again 0.19 to 0.22 s (n=4). One round is left out by the rule above.
- **An earlier version of the app** gave the last two rows (started by a test tool, with 6 GB and 1280x800), the first start above and the two times in the next two points. Since then we removed a clipboard port, a memory-saving option and a software security chip, and changed the window and the second start after a failure. With that tool and those settings a cold start takes 2.39 s with the present version (2.34 to 2.40 s, n=4, one more left out by the rule above); before it was 2.38 s against 17.76 s (n=4 and 5).
- **"Login screen"** is the first picture after which the screen stays as it is, apart from the line with the clock at the top: in three recorded starts, that line was complete 0.3 to 0.4 s later. The time comes from the app's own record of every frame ([`bench/visible.py`](bench/visible.py)). Pictures of the Mac's display showed the login screen within 0.2 s of that.
- **After opening it again** you first see the lock screen as it was when the window was closed. Android's own next picture, with the current time, came 1.17 s after opening (0.20 to 1.19, n=6).
- Every run: [with the app's own settings, and each change alone](../showcase/results/2026-12-23-mac-default-settings.json); from the earlier version, [cold starts](../showcase/results/2026-12-23-mac-start.json) and [pauses and checks](../showcase/results/2026-12-23-mac-app.json).

## Why it starts faster

Most of the 18.06 seconds were waits for things a virtual machine does not have. Each change has a switch to go back, and the cost is what the start takes longer with only that one switched off (n=3 each). Some waits run at the same time: the costs add up to 17.4 s, but all five changes together save 15.3 s.

| Cause | Costs | Switch back |
|---|---|---|
| Android waits for a security chip that is not there | 9.9 s | `GB_HVF_TPM0_PLACEHOLDER=0` |
| The boot animation plays to its end after the system is ready | 3.8 s | `GB_HVF_NO_BOOTANIM=0` |
| Android waits for each USB sound card that was there before it | 2.2 s | `GB_HVF_SOUND_BUS=0` |
| Mains power was reported late, and Android celebrated a charger being plugged in | 1.3 s | `GB_HVF_EARLY_POWER=0` |
| Android waits for 111 kernel modules, six disk settings and the keyboard | 0.2 s | `GB_HVF_FAST_INIT=0` |

The stand-in is an empty folder where the chip would be. It only ends the wait. A program that tries to use it still gets an error, with a different text. Key storage is in software either way. The modules now load beside the rest, and Android opens your data only after they are there. If they do not load in 10 seconds, the machine stops before it touches your data.

## How it works

1. `setup.sh` fetches the open parts and checks each one by SHA-256 against [`inputs.tsv`](inputs.tsv). It reads Google's file once and keeps the partitions the machine needs, unchanged.
2. The partition that belongs to the hardware is rebuilt for a virtual machine: display, sound, Bluetooth and key storage come from Android's own virtual device, Cuttlefish, build 16373615 on Android's public build page. If Google takes that build down, `setup.sh` cannot finish until this project moves to another one.
3. QEMU, from [UTM](https://github.com/utmapp/UTM), runs the machine with Apple's Hypervisor. Mesa in the guest and virglrenderer on the Mac pass the graphics on to Metal.
4. The app shows the picture, starts the machine and pauses it.

At the end, `setup.sh` compares the image with the one we tested, by hash.

## Safety and privacy

- **The virtual disk is a plain file.** Android encrypts its data, but the keys are guarded by a program inside the same machine, not by a chip. A short PIN could be guessed by someone who has the file. Turn on FileVault: it is what protects the guest on a lost Mac.
- **A paused machine keeps its memory**, storage keys included, even while its screen is locked. macOS encrypts what it swaps out.
- Every installation makes its own debugging key (adb) and puts its public half into its own image. No port leads into the guest unless you start `gbos-run` with `--adb-port`, which listens on 127.0.0.1.
- **The way out is open.** Every Android app with internet access can also reach programs that listen on your Mac's own 127.0.0.1, at the address 10.0.2.2; macOS does not ask about that. The devices in your home network are behind the question about the local network (see above). Your router is not, if your Mac uses it for DNS: Android could open a connection to its settings page while the question was open.
- With the Android emulator installed, the virtual Bluetooth radio listens on the Mac's own loopback addresses only (seen with its version 1.0.29), without a password. Another program on your Mac, or an app in Android, could join it. Switch Bluetooth off in the app's Settings if you do not want that.
- The rebuilt partition is not covered by Google's signature, so the machine starts without Android's verified boot.
- Google's file, the image made from it and the app stay on your Mac. Do not pass them on.

## Files and tests

| Path | Contents |
|---|---|
| `setup.sh`, `inputs.tsv` | The build, and the list of everything it fetches with SHA-256 |
| `build/` | Tools, sources, the Mac side and the Android side |
| `disk/` | Reads Google's file, builds the hardware partition and the disk; `reset-disk.py` is the factory reset |
| `host/` | The app, the runner and the launcher for QEMU |
| `patches/` | Our changes to gbos-vm, virglrenderer, Mesa and CocoaSpice |
| `bench/` | How the times above were taken |

The tests need no network, no Google file and no virtual machine. The last one takes checks out of a copy, one at a time, and fails if no test notices:

```sh
bash tests/mac/setup-test.sh
bash tests/mac/run-test.sh          # needs Apple's Command Line Tools
python3 -I tests/mac/disk-test.py
python3 -I tests/mac/window-test.py # needs them too
python3 -I tests/mac/mutate.py
```

`tests/mac/guest-yv12-test.sh` is not one of them: it runs inside a started machine and checks the colours of video frames in four sizes. 720x1280 is expected to fail.

## License and thanks

What derives from gbos-vm is MIT, like gbos-vm itself; our own scripts are GPL-3.0-or-later, like the rest of the repo. The table is in [LICENSES.md](LICENSES.md), with the origin and licence of every part that is built on your Mac.

Thank you to [gbos-vm](https://github.com/skylartaylor/gbos-vm), and to [UTM](https://github.com/utmapp/UTM) with its versions of QEMU, virglrenderer and CocoaSpice, [Mesa](https://mesa3d.org), [MoltenVK](https://github.com/KhronosGroup/MoltenVK), [QEMU](https://www.qemu.org) and the Android Cuttlefish team.
