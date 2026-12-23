# Open Googlebook OS in a browser tab

**English** · [繁體中文](README.zh-TW.md) · [简体中文](README.zh-CN.md) · [日本語](README.ja.md)

[![Open in your browser](../showcase/button-browser.svg)](https://akari-sora.github.io/gbos-web/)

Tried so far only on Macs with an Apple M6.

Google's official Googlebook OS (arm64 edition) inside one Chrome tab, from the recovery file you download from Google. Nothing to install, nothing to build. Part of [Googlebook Anywhere](../README.md). It has no internet and no sound yet.

[![Desktop in a browser tab with the Settings window open](../showcase/way-web.webp)](../showcase/way-web.mp4)

## Quick start

You need Chrome on a computer, about 5 GB of free memory, and free disk space: 7.7 GB for the file, and for the browser up to 6 GB for a moment and 4.7 GB afterwards.

1. **Download the system from Google.** One file, [recovery.zip](https://dl.google.com/device/recovery/quartz-user/16560795/recovery.zip), 7.7 GB, straight from Google. Google's server lets no other web page read it, and we do not pass it on, so you download it yourself, once. Read [Google's terms](https://developers.google.com/googlebook) first.
2. **Choose the file on the page.** The page reads it once. Use a normal window, not an incognito one.
3. **Wait one to three minutes, once.** Only some updates of this page need it again. The first start takes about 70 seconds on an otherwise idle M6 Mac, and longer on a slower or busy computer. You can look at other tabs meanwhile: the title of this one says when it is ready. Clicks count only after the line under the picture says **Ready**. On [later visits](#later-visits), the desktop is there in 0.3 seconds while its files are still in the computer's memory. When they have to be read from the disk, it takes longer.

> This is not an official Google project. Neither the repo nor the page contains a file from Google's recovery image: you download the image from Google, and it stays on your computer.
>
> <a id="google-terms"></a>**Google's terms for the image.** Google's [download page](https://developers.google.com/googlebook) says: "Recovery image files are provided solely for use on your personal or organization-managed Googlebook devices and may not be disassembled, decompiled, reverse engineered, modified, or redistributed except as expressly permitted by the license terms accompanying your device." The page also says that downloading and using the software is subject to the [Google Terms of Service](https://policies.google.com/terms) and the [Google Privacy Policy](https://policies.google.com/privacy). This project contains no file from Google's recovery image and has no permission from Google. Read the terms and decide for yourself whether you may use the image this way.

## What works, and what does not

| | State |
|---|---|
| Desktop, windows, taskbar | Works |
| Mouse | Works |
| Touch | Implemented, not tested |
| Settings and Files | Show their content about 5 s after a click once the [second save](#second-save) is done; before it, after 14.0 s (median; 13.3 to 15.1 s) |
| Keyboard | Works, always with the US layout. No Chinese or Japanese input yet |
| Internet, sound | Not there yet |
| Setup wizard | Skipped |
| Files and settings after closing the tab | Not kept |

- **Tested by us:** the page in Chrome 159 on Macs with an Apple M6, served from the same computer, with recovery build 16560795.
- **Not tested:** the page on Linux, on Windows, in other browsers or on other processors.
- **If Android's sign-in picture appears** ("User", "Use as guest"), its graphics service has stopped and come back by itself. Click **User**, and the desktop is there again.
- **Two rare faults while Android starts,** causes not known yet: Android stands still, or one of its system services (apexd) stops and the start ends. The page then starts Android again by itself: after three minutes without a new step in the first case, at once in the second. Under the picture it then says that the last start did not work and that it starts from the beginning.
- **No room left when a new version of this page takes over:** if this browser's storage is completely full then, the page deletes a saved desktop that the new version cannot use, and prepares a new one by itself. It then says that the old one can no longer be used. If there is still no room, or if the new version can use the saved desktop, the page stops and says that there is no room left. Free some space on the disk, then open it again. Tested with the browser's storage limited; a disk that is really full was not tried.

## How fast

[![Real time: a saved desktop comes back, then Settings and Files open](../showcase/browser-return.webp)](../showcase/browser-return.mp4)

A later visit, in real time. [Video, 1080p](../showcase/browser-return.mp4)

On a later visit, the saved desktop is on screen after **0.31 s** and answers a command after **0.54 s**. That is from the second save, on an Apple M6, with the page served from the same computer and its files still in memory. For [wasmdroid](https://github.com/Aditya1404Sal/wasmdroid) with its phone system we measured 1.06 s and 1.45 s. Our first visit is clearly slower than wasmdroid's.

The page on its web address, by itself, on the same chip: right after the visit before, the running desktop is there after 0.29 s and takes clicks after 0.39 s. With the page before this update, that was 0.26 s and 0.43 s. When the files have to be read from the disk, it is there after 0.36 s and takes clicks after 0.48 s; before this update, 0.55 s and 0.77 s. For that, the files were put out of the computer's memory; a restart was not measured. A stored picture of the desktop shows sooner, after 0.1 s.

All conditions and every run: [docs/BENCHMARKS.md](../docs/BENCHMARKS.md#browser).

## Later visits

The first start happens once, and again only after some updates of this page; the page then says so, and your image stays. The page saves the started desktop in the browser, before you have touched anything, and every later visit begins there.

[![First visit at 10 times the speed: the page reads the recovery file, Android starts, and the desktop appears](../showcase/browser-first.webp)](../showcase/browser-first.mp4)

First visit at 10 times the speed. [Video](../showcase/browser-first.mp4)

![The page on a later visit: the saved desktop, below it the line that says what you change is not kept, and the two buttons that delete it](../showcase/browser-saved.webp)

<a id="second-save"></a>**The second save.** After the first start, Android still has work to finish. When it is done, the page saves a second time, and apps open faster from then on. The line under the picture asks you to wait: about two minutes on an Apple M6. You can look at other tabs, but do not click on the desktop. A click ends the wait, and the next visit tries again.

- **What you change on the desktop is not kept.** The next visit starts from the same saved desktop.
- The saved desktop is not encrypted. It stays in this browser, on this computer.
- To do without it, clear the box beside the file chooser. Every visit then takes about a minute to start.
- The buttons under the picture delete the saved desktop, or your image together with it.
- When a start ends or stands still, the page starts it again by itself: twice when it ended, once after three minutes without a new step. If that does not help, it says so.
- When a saved desktop does not start twice in a row, or the disk is too slow to save it, the page says so and stops saving. **Try again** turns saving on again.
- An update of Chrome does not cost you the saved desktop: it came back in Chrome 160 after a save in 159, and the other way round. If it ever does not start, the page starts from the beginning once and saves a new one.
- **An update of this page** is loaded while you still use the version you have, and the next visit shows the new one. Chrome itself chooses when it begins: in our tests that was between 4 seconds and about a minute after the page was opened. Known limits: if you close the tab while it is loading, the largest file, the kernel (14 MB), is loaded from the beginning on the next visit. And if the open-source disks have changed and could not be loaded in time (the tab was closed, there was no room, or the whole update took longer than four minutes), the first visit with the new version loads what is missing; the page then shows how much is there.
- The browser needs up to 6 GB of disk space for a moment and 4.7 GB afterwards: 3.4 GB for your image and up to 1.3 GB for the started desktop, which is packed. If there is no room for the second save, the first one stays.

## How it works

1. The page brings the open source parts, 54 MB: the kernel, the renderer, our boot image and the drivers. None of them comes from Google's recovery image.
2. The page reads the 2.95 GB it needs from Google's file, not all 7.7 GB, and unpacks three partitions (system, system_ext and product) into the browser's private storage. They stay unchanged and are only read. From a fourth, system_b, it keeps the apps' precompiled code and leaves out the large AI model files.
3. [unkernel](https://github.com/pithings/unkernel) runs Linux and an arm64 processor as WebAssembly. Our small boot image starts Android's own first program from the official partitions. On the first visit the image's own tools also compile the SELinux policy, and the browser keeps the result.
4. The part of the system that belongs to the hardware comes from LineageOS's image for virtual machines, in wasmdroid's release.
5. Android draws through virglrenderer and WebGL 2 on your graphics card.
6. After the first start, the page writes the memory and the picture data of the running machine to the browser's storage, and once more when Android has nothing left to do. The next visit loads them instead of booting.

## Safety and privacy

- The page talks only to the address it came from. Nothing is uploaded.
- Google's partitions and the saved desktop stay in this browser's private storage. The saved desktop is not encrypted. The buttons under the picture delete them.
- Android's SELinux protection is on, with our own additions to its rules. Android's verified boot is not. Do not enter anything important in it.

## Build and run it yourself

You can also build everything from source with Docker and serve the page on your own computer. Commands, options, files and tests: [BUILD.md](BUILD.md).

## License and thanks

This directory has more than one license; the table is in [LICENSES.md](LICENSES.md). Our own code is GPL-3.0-or-later, like the rest of the repo: the page, `run.sh`, `build.sh`, the benchmark and our own programs in the boot image. The two scripts that control the builds of the kernel and the renderer are GPL-2.0-or-later, because they belong to the source of those GPL-2.0 works. What derives from unkernel, wasmdroid, Linux and virglrenderer keeps the licenses of those projects. The built kernel as a whole is GPL-2.0-only. The notices for the built files are in [NOTICES.txt](NOTICES.txt).

This module stands on [unkernel](https://github.com/pithings/unkernel) by Pooya Parsa and [wasmdroid](https://github.com/Aditya1404Sal/wasmdroid) by Aditya Salunkhe. Without their work it would not exist.
