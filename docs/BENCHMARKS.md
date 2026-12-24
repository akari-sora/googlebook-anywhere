# Benchmarks

**English** · [繁體中文](BENCHMARKS.zh-TW.md) · [简体中文](BENCHMARKS.zh-CN.md) · [日本語](BENCHMARKS.ja.md)

How fast the browser, tablet and Mac modules are: every time on the other pages comes from here, with its conditions and a link to the raw data. The list behind the counts of [starts that went wrong](#page-update) is not published. Times are medians, unless a line says something else.

## All results

| What was measured | This project | Compared with | Runs |
|---|---|---|---|
| Browser, return visit: until the first picture | **0.31 s** | 1.06 s, [wasmdroid](https://github.com/Aditya1404Sal/wasmdroid) | 10 each |
| Browser, return visit: until the restored system answers a command | **0.54 s** | 1.45 s, wasmdroid | the same 10 |
| Browser, return visit: opening Settings, and opening Files | **3.7 s** and **3.6 s**, after the second save | 11 to 25 s, before the second save | 8 each |
| Browser, return visit since the update of 24 December, files still in memory: until the running system's first picture | **0.29 s** | 0.26 s, the page before the update | 6 each |
| Browser, return visit since the update of 24 December, files read from the disk: until the running system's first picture | **0.36 s** | 0.55 s, the page before the update | 6 each |
| Browser, return visit to the page before its update: until the desktop with its taskbar | **0.27 s** | not compared | 14 |
| Browser, first start: from choosing the image file until the desktop is there and saved | **about 70 s** | not compared | 6 |
| Tablet, first start of Chrome after Googlebook OS boots: from the launch command to the finished page | **8.05 s**; **11.5 s** until Chrome's message has gone | 42.3 s, the same build with our speed settings switched off | 12 each |
| Tablet, the same without the setting that switches off packages | **14.5 s**; **15.1 s** until Chrome's message has gone | 44.8 s, the same build with our speed settings switched off | 20 each |
| Tablet, first start of Chrome, three earlier sessions | **8.6 to 9.25 s** | 32.0 to 41.5 s, the same builds with our speed settings switched off | 3 each per session |
| Tablet, first start of Chrome, 6 settings of 23 December | **8.6 to 11.6 s**; about 11.5 to 13.0 s (estimate) until Chrome's message has gone | not measured with the speed settings off | 11 or 12 each |
| Tablet, first start of Chrome, our newer settings of 23 December | **6.95 s**; about 11.6 s (estimate) until Chrome's message has gone | 12.4 s, our own earlier settings; about 13.1 s (estimate) | 20 pairs |
| Mac, from opening the app to the login screen, the machine being off | **2.75 s** | 18.06 s, with all five changes switched off | 5 each |
| Mac, from opening the app again to the lock screen, the machine being paused | **0.20 s** | 0.20 s: the changes are about the start only | 5 each |

In the tablet's starts of 32.0 to 41.5 s, our own start script also compiled seven apps again after every boot. That may have made them slower. With the speed settings on, 24 background packages of Googlebook OS are switched off (25 in the earlier sessions). Part of the gain comes from that: in earlier sessions this setting alone about halved the time. The other settings alone also make the start much faster. [Details](#tablet)

The tablet's sessions were recorded in different ways: compare only times from the same session.

## Browser

### Return visit

![Return visit side by side: this project shows its desktop after 0.31 s, wasmdroid its phone after 1.06 s](../showcase/browser-race.webp)

Real time, two separate runs on the same computer, for each project the one nearest to its median: 0.31 s and 1.06 s. [Full video](../showcase/browser-race.mp4)

- **The systems differ.** Ours is the official desktop image at 1920x1080 with 8 virtual processors; [wasmdroid](https://github.com/Aditya1404Sal/wasmdroid) runs LineageOS on a phone screen with 4.
- **The first picture is the whole desktop**, with the taskbar, the icons and the calendar card; only the clock still shows the time when it was saved. It appears 3.4 times as fast as wasmdroid's (medians: 314.5 and 1064.5 ms).
- **Conditions:** medians from one Mac with an Apple M6, headless Chromium 159, the two projects taking turns, both read from the same computer with the files already in its cache, the screen sampled every 50 ms. Our desktop was the page's own [second save](../web/README.md#later-visits); from the first save, the answer takes about twice as long. Version: commit `6de22d8`.
- Every run, the noise check (this project against itself) and the checksums of the files used are in [`bench/results/`](../web/bench/results/2026-12-23-return-visit.json).
- The rules, written before the counted runs, and the one change made to them later are at the top of [`bench/ab.mjs`](../web/bench/ab.mjs).

### First visit

- The first start takes about 70 s on an otherwise idle M6 Mac, longer on a slower or busy computer. In six runs of the [page before its update](#published-page) the median was 68.6 s, the shortest 66.3 s and the longest 83.9 s. The version before it, on the same day, took 72, 77 and 82 s; that is too few runs to call it a difference. The second save followed 108 to 126 s later. Every run: [the page before its update](../web/bench/results/2026-12-23-web-address.json), [version before](../web/bench/results/2026-12-23-app-times.json)
- **Reading Google's file: 2.5 s instead of 13.6 s**, because the page now reads only the 2.95 GB it needs, in several threads. From opening the page until the desktop is finished: 63.5 s instead of 78.0 s; the single runs took 61.7 to 71.4 s and 72.4 to 78.5 s. Medians of three runs each, taken in turn, on an Apple M5 Ultra, in Chrome for Testing 159 without a window, drawn by the CPU. The file came from memory, because it had been read before, and a virtual machine ran on the same computer. Do not compare this with the 70 s above: that was another chip, and its graphics chip did the drawing. [Every run](../web/bench/results/2026-12-23-import.json)
- **Our first visit is clearly slower** than wasmdroid's when both start their system from zero, and before that ours has to read Google's file once. wasmdroid's normal first visit loads a finished saved phone from its server. We cannot offer that, because it would contain Google's code. Counted numbers will follow; they will run until the icons are drawn and a click gets an answer.

### Opening apps

Opening apps was counted separately, for the table at the top: one click 1.5 s after the first picture, nothing recorded, and the time runs until the last change in the window. The times after the second save are medians of 8 visits each, two from each of four saved desktops; the ranges are 3.5 to 4.6 s (Settings) and 2.7 to 4.7 s (Files). For the time before it there is only the range of all visits (39 in all; for 28 of them, the time ends when the window is within 2% of its picture 30 s after the click), because they differ a lot. The clip on the [browser page](../web/README.md) is one visit that was recorded, and takes a little longer. [Every run](../web/bench/results/2026-12-23-app-times.json)

<a id="page-update"></a>
### The page since its update of 24 December

The page that the web address serves since this update, and the page from before it, opened in turn on the same Mac on 24 December (Apple M6, 24 GB, Chrome 159 without a window). The files came from the same computer, so the way through the internet is not in these times. [Every run](../web/bench/results/2026-12-23-web-update.json)

| Return visit | New page | Page before the update |
|---|---|---|
| Files still in the computer's memory: until the running system's first picture (6 visits each) | **0.29 s** (0.28 to 0.30) | 0.26 s (0.25 to 0.27) |
| Files still in the computer's memory: until it takes clicks (6 visits each) | **0.39 s** (0.37 to 0.41) | 0.43 s (0.40 to 0.45) |
| Files read from the disk: until the running system's first picture (6 visits each) | **0.36 s** (0.36 to 0.36) | 0.55 s (0.55 to 0.56) |
| Files read from the disk: until it takes clicks (6 visits each) | **0.48 s** (0.45 to 0.49) | 0.77 s (0.74 to 0.80) |

The times are medians, with the lowest and the highest in brackets. They start when the page is opened. The new page also shows a stored picture of the desktop after about 0.1 s; that is only a picture, and it is not counted here. The same file also holds earlier series of visits. They are marked as not used, with the reason.

- **Files still in memory:** Among the visits counted, the system's first picture came later in each one to the new page than in any to the page before the update. The times until clicks count overlap, so we do not say which page is faster there.
- **Files read from the disk:** Right before each of these visits, the browser, its profile and with it the saved desktop were put out of the Mac's file cache; the Mac was not restarted. During each of them, the disk read at least 1.4 GB (new page) and 2.9 GB (page before the update); the saved desktop that a visit loads has 1.1 and 2.6 GB there. Among the visits counted, the system's first picture came sooner in each one to the new page than in any to the page before the update. Clicks counted sooner in each of them than in any to the page before the update.
- **First start of the new page:** 62, 63 and 74 s, from choosing the image file until the desktop is there and saved (3 runs).
- **Settings and Files on the new page:** once the second save is done, they showed their content 4.3 s after the click (median; 3.6 to 4.3 s, 3 clicks); before it, after 14.0 s (13.3 to 15.1 s, 3 clicks). The time runs until the window looks as it does 30 s after the click, within 2%. The page before the update was not measured in the same series. The second save was done 105 s after the first.
- **Memory:** on later visits, the whole browser took 4.8 GB at its peak (4.8 to 4.9 GB, 12 visits). The page before the update took 4.7 GB, counted in the same way.
- **Download:** the first visit gets 54 MB from the web address. Google's file, 7.7 GB, comes on top.
- **Disk space:** 5.6 GB at most, while two saved desktops are there for a moment, and 4.6 GB afterwards (Apple M6, 3 runs, one of them with the second save, looked at ten times per second). The page asks for 6 and 4.7 GB, to leave some room. Measured on Macs only.
- **Starts that went wrong:** on 23 December we counted 20 full starts and 60 short ones on an Apple M6. They used the boot image of this page, but in a test page of ours and with the complete driver image instead of the smaller one that the web address serves. No start ended by itself, and neither Android's graphics service nor its system service apexd stopped. Android did not stand still in any of the 20 full starts either. In 2 of 362 earlier ones, over several of our images, it did, so 20 starts do not show that this is over. For a short start, the page is opened and closed again after 5.5 s, about when the first picture appears and long before the desktop is there; whether Android stands still cannot be seen in it. In every full start, one of Android's own setup steps, the one for compressed memory (mmd_setup), stops with an error. That does not stop the start. The list of all these starts is not published.

<a id="published-page"></a>
### The page before its update

The files that the web address served on 23 December, before the update that packs the saved desktop, counted on an Apple M6 with nothing else running. They came from the same computer, so the way through the internet is not in these times. One more run opened the public address in a window: its three later visits are counted here, its first start (69.6 s) is not. [Every run](../web/bench/results/2026-12-23-web-address.json)

- **Return visit:** the desktop with its taskbar was in the picture after 0.27 s (14 visits, 0.26 to 0.29 s). Each visit came right after the save or the visit before it, so the 2.7 GB it reads were still in the computer's memory. When they come from the disk, it takes longer: [measured since the update](#page-update). Do not set this against wasmdroid's 1.06 s above: only the two times there were measured in turn, in the same way.
- **Settings and Files:** once the second save is done, they show their content 4.1 to 4.9 s after the click (4 clicks, median 4.6 s). Before it, that took 13.5 to 22.3 s (9 clicks, median 18.8 s). Here the time runs until the window looks as it does 30 s after the click, within 2%; small text may still be missing then. The count above runs until the last change in the window; after the second save, that came up to 0.9 s later.
- **Download:** the first visit gets 55 MB from the web address. Google's file, 7.7 GB, comes on top.
- **Disk space:** 6.3 GB at most on a Mac. All files together are 10.4 GB long; the Mac does not store their empty parts. The page asked for 11 GB on Windows then: an estimate from that length, not a measurement.

### Memory

- **Memory, an earlier version of the page:** at its peak, the whole browser took 4.4 GB with ours. With wasmdroid it varied between 3.9 and 4.7 GB, in two series of 10 runs on the same day, with the same version and settings; we do not know why.

## Tablet

The first start of Chrome after Googlebook OS boots, from the launch command to the finished example.com page, in seconds, on one Galaxy Tab S9 (December 2026). A test tool gave the launch command; it was not a tap on the screen. In each session both sides are the same build of our app, with our speed settings switched off and with them on. So "off" is no older version, and it is not Google's system on a Googlebook.

### Speed settings off and on, 23 December

| 23 December | Finished page, median | First text, median | Finished page, every start, in seconds |
|---|---|---|---|
| Speed settings off | 42.3 | 42.3 | 42.08, 41.98, 46.92, 42.37, 42.15, 43.90, 45.75, 46.12, 48.04, 42.25, 37.29, 37.44 |
| Speed settings on, page finished | **8.05**, 5.2 times as fast (4.9 to 6.6) | 7.54 | 5.78, 8.96, 8.90, 8.07, 6.91, 6.18, 8.31, 8.11, 8.03, 5.58, 6.52, 8.95 |
| Speed settings on, page finished, message gone | **11.5**, 3.6 times as fast (3.5 to 4.0) | 7.54 | 11.27, 11.91, 11.40, 11.51, 11.78, 12.15, 11.61, 10.96, 11.96, 11.09, 11.51, 11.34 |

**Part of the gain comes from programs that do not run.** With the speed settings on, 24 background packages of Googlebook OS are switched off, among them those for speech recognition and reading aloud and for certificates that apps ask for. This session does not show how much of the gain that is. In earlier sessions we measured this setting alone: it brought 46.0 s down to 24.6 s, and 45.8 s down to 20.8 s (table under “Earlier sessions”). Our other settings save a lot of time on their own too, and the two effects overlap; how much they bring with this build without this setting is in the next table.

Both multiples are calculated from the unrounded medians and then rounded down; before that they are 5.26 and 3.68. The 95% intervals, calculated over the 12 pairs of starts, are 4.9 to 6.6 and 3.5 to 4.0; their ends are rounded down too. The time until the first text is not used for them.

- **Start:** a test tool gives the launch command about 37 s after Googlebook OS has reported that it is up. The system is then still busy with its own start. The time begins with a mark in the same recording, shown just before the command. In 2 of the 12 starts with the settings on (one of them is the start in the clip), the mark came onto the screen late, by 0.10 and 0.05 s, so these two times are that much too short. With this delay added, the median is 8.07 s instead of 8.05 s; the multiple is still 5.2.
- **End:** the first picture in which the page is finished, as far as it fits in the window: its icon and the paragraphs that can be seen. A program finds it by comparing the recording with fixed pictures of the finished page. One thing is left out, as fixed before the first start: at the bottom of the window Chrome shows the message “Chrome is loading flags from a command-line file …” for about 7.5 s. In all 12 starts with the settings on, it still covered the lowest visible lines at that moment; the visible page around it was finished. With the settings off, it had gone at least 4 s before. If you wait until it has gone (the first picture without any trace of it), the median with the settings on is 11.5 s, and the multiple 3.6 (95% interval 3.5 to 4.0). We made this second count on 24 December, after the session.
- **A second start of Chrome:** in the same 24 rounds, Chrome was ended and started a second time about two minutes after boot (121 to 127 s); its files had already been read. The page was finished after 14.2 s with the settings off (12.0 to 17.6 s) and after 2.8 s with them on (2.4 to 4.1 s), medians of 12 each. This is not the time we had chosen to judge the session by, so we give no multiple. Chrome's message is not counted, and we have not measured when it had gone. In this session of 23 December and in the one without the setting that switches off packages, in the night of 23 to 24 December, no start with the settings off is later than about two minutes after boot.
- **The rules were written down before the first of these starts.** 12 starts on each side, the sides taking turns, each one the first start of Chrome after a new start of Googlebook OS. Every start that got as far as the launch command counts, unless the check afterwards showed the wrong build or a wrong setting; such a start is repeated and listed here. That never happened. A few more starts, before and after these, only tested the setup; they are not in the list, and their times were not used.
- **A start counts as 80 s** if no finished page appears within 80 s, if the page was not complete when the recording ended, or if the recording was lost. That never happened.
- **"Off" covers every setting that is there for speed.** Two exceptions, to our own disadvantage: a step of our own start script that compiled Chrome and six other apps again after every boot, and a wait of 5 s during the boot that comes from our own start order, are switched off on both sides. Leaving them in could have made "off" slower. Settings that only make something work are the same on both sides. One of them brings the effect of one speed setting with it, so the "off" side has that too. Android's limit on background processes was on for both sides, as Android has it by default, and it ended none of our processes in these starts. When we read it out after each start, Android counted at most 6 of our processes; the limit is 32. With settings that start more processes, Android ended 4 of them in a check before these starts, but none in the same check afterwards. So we do not know whether the limit was still enforced at the end.
- **Some background work is only postponed.** With the settings on, the work that apps do after a boot waits until the app is started for another reason.
- **Chrome had been compiled on the tablet before.**
- **Chrome's profile stays the same** from start to start, on both sides alike. So a part of the example.com page may come from Chrome's own cache.
- **Chrome ran** with the renderer setting that our app makes (`--javaless-renderers=disabled`), and without logs, startup trace and developer access. Both sides ran a test build of our app that can be debugged, so that our tool could read the settings back from the running system. A normal build may give other times.
- **The clip on the [tablet page](../tablet/README.md)** shows start 4 with the settings off (AA4) and start 4 with them on (AB4): the ones nearest to the median of each side, and of two equally near ones the earlier. This rule, too, was written down before the first start.
- **The tablet lowers its own CPU clocks when it gets warm.** In our logs that begins at about 35 to 37 °C at its surface. We did not change this. During these starts the fast core ran at 2254 MHz with the settings off and 2244 MHz with them on (medians; its top speed is 3360 MHz). Android's last reading of the tablet's surface before Googlebook OS was started was 38.5 °C and 39.5 °C; it can be some seconds old.

Started 5 minutes after Googlebook OS has reported that it is up, Chrome's first start, until the page is finished, is 2.6 times as fast with the speed settings on (single pairs of starts: 1.7 to 2.8 times): 5.55 s off, 2.08 s on, medians of 6 starts each, same test build. By then the system itself had already started Chrome in the background, in all 12 starts. Chrome's own message was not seen in these starts, so there is no second figure. Measured in a separate session on the afternoon of 24 December; not to be compared with the other start times on this page. 24 background packages are switched off with the settings on.

Every start of that session, in seconds: 5.30, 6.46, 4.36, 5.79, 5.13, 5.91 with the settings off, 1.96, 2.64, 1.72, 2.20, 1.81, 3.43 with them on.

### The same without the setting that switches off packages, night of 23 to 24 December

| Night of 23 to 24 December | Finished page, median | First text, median | Finished page, every start, in seconds |
|---|---|---|---|
| Speed settings off | 44.8 | 44.1 | 40.51, 42.27, 41.27, 46.00, 45.55, 47.82, 41.94, 41.71, 49.72, 45.86, 43.55, 49.03, 41.67, 47.44, 41.87, page not complete, 41.03, 44.72, 44.96, 46.22 |
| The other speed settings on, page finished | **14.5**, 3.1 times as fast (2.8 to 3.3) | 13.9 | 10.82, 15.81, 13.02, 13.96, 13.71, 14.23, 15.65, 21.79, 14.96, 17.33, 11.22, 15.76, 12.13, 10.72, 13.27, 14.71, 11.25, 14.74, 14.69, 14.87 |
| The other speed settings on, page finished, message gone | **15.1**, 2.9 times as fast (2.7 to 3.1) | 13.9 | 11.87, 17.83, 14.14, 16.26, 14.48, 15.12, 15.85, 21.79, 15.14, 17.33, 14.02, 16.95, 14.13, 12.71, 13.62, 15.49, 12.26, 15.53, 14.87, 16.77 |

The setting that switches off 24 background packages was off on both sides, so it switched off none of them. Everything else is as in the session above: the same build, the same rules and the same way of measuring, with 20 starts on each side. With the other settings on, some background work still starts later. A few other packages were switched off on both sides; this setting does not touch them. These rules, and that we publish the result whatever it is, were written down before the first start. The two sessions stand side by side: neither replaces the other, and the share of the setting cannot be calculated from them.

Both multiples are calculated from the unrounded medians (to two decimals: 44.84, 14.46 and 15.13 s) and then rounded down; before that they are 3.10 and 2.96. The 95% intervals, calculated over the 20 pairs of starts, are 2.8 to 3.3 and 2.7 to 3.1; their ends are rounded down too. The time until the first text is not used for them.

No start had to be repeated. An earlier attempt at this session stopped by itself after four minutes, before any timed start, because settings from the test before it were still on the tablet.

- **A start counts as 80 s** if no finished page appears within 80 s, if the page was not complete when the recording ended, or if the recording was lost. The table shows such starts in words. For the last two cases we calculated the multiples a second time, with the time at which the recording ended or the time at which the page's text was found, and give the smaller ones. Here that changes nothing: in the one start whose page was not complete, the recording ended at 49.66 s. But nothing in it changed after 44.49 s; with that time the multiples would be 3.0 and 2.9. A start without any text found stays at 80 s in both.
- **Not recognised by the program:** 1 start. The last picture was then judged without knowing which side it came from.
- **Other work on the computer that controls the test:** during some of these starts that computer did something else as well: files were read or copied, and an app was signed. In 5 starts this fell inside the measured time (3 with the settings off, 2 with the other settings on). They all count; we decided that before we saw any time. The times come from a recording made on the tablet itself, so we expect no effect, but we cannot rule one out. Without these 5 starts the multiples would be 3.0 and 2.9. One of them, the start of 44.96 s with the settings off, is one of the two that make the median: if nine seconds of signing made it only 0.03 s slower, the 3.1 would be 3.0 as well.
- **Chrome's message at the bottom of the window** is not counted for the finished page here either (see “End” in the session above). At that moment it still covered the lowest visible lines in 18 of the 20 starts with the other settings on, and in none with the settings off. If you wait until it has gone, the median with the other settings on is 15.1 s, and the multiple 2.9 (95% interval 2.7 to 3.1). So read the 3.1 in the table as about three times.
- **Android's limit on background processes** ended none of our processes in these starts either. When we read it out after each start, Android counted at most 6 of our processes. With settings that start more processes, Android ended 10 of them in a check before these starts, but none in the same check afterwards. So we do not know whether the limit was still enforced at the end.
- **The mark** at which the time begins is late in 5 of the 40 recordings, by 0.75, 0.36, 0.09, 0.04 and 0.03 s, so these times are that much too short. In the two largest cases the recording itself began too late. With this delay added, the medians are still 44.8, 14.5 and 15.1 s, and the multiples 3.1 and 2.9.
- **The tablet lowers its own CPU clocks when it gets warm.** In our logs that begins at about 35 to 37 °C at its surface. We did not change this. During these starts the fast core ran at 2214 MHz with the settings off and 2195 MHz with the other settings on (medians; its top speed is 3360 MHz). Android's last reading of the tablet's surface before Googlebook OS was started was 39.2 °C and 39.5 °C; it can be some seconds old.

### Earlier sessions

These were recorded in other ways than the two sessions above: Chrome's time ended with the last change of the picture, and Chrome ran with other settings. Compare only times from the same session.

Chrome's message is not counted in these sessions either. On 22 December and in the night after it, it still covered the lowest visible lines at the end in all 3 starts of each session with the settings on. We have no second time for them, so 3.5 and 4.2 hold only without the message. On 20 December it did not appear in any of the 6 starts, so 41.5 s against 8.6 s is a comparison without any message. In the other tables of 19 and 20 December we have not checked it.

| | Speed settings off | Speed settings on |
|---|---|---|
| 20 December, every start | 39.3, 41.5, 44.2 | 8.53, 8.59, 9.20 |
| 20 December, median | 41.5 | **8.6**, 4.8 times faster |
| 22 December, every start | 30.3, 32.0, 38.3 | 5.8, 9.25, 13.5 |
| 22 December, median | 32.0 | **9.25**, 3.5 times faster |
| Night of 22 to 23 December, every start | 30.4, 37.1, 41.2 | 6.40, 8.85, 12.96 |
| Night of 22 to 23 December, median | 37.1 | **8.85**, 4.2 times faster |

When Chrome was started was not fixed in these three sessions: roughly 25 to 55 s after boot.

With the speed settings off, our own start script also compiled Chrome and six other apps again after every boot. We added that step ourselves on 10 December, and one of the settings turns it off. That may have made this side slower.

In the start of 12.96 s the recording ended before the whole page could be seen, so it took at least that long. The median stays the same.

Two starts with the speed settings off, 30.3 s on 22 December and 30.4 s in the night after it, began with package changes left over from an earlier start, which were undone during that boot. Both are the fastest of their three, so this probably made our gain look smaller.

**Part of the gain comes from programs that no longer run.** One of the speed settings switches off 25 background packages of Googlebook OS, among them those for speech recognition and reading aloud, for certificates that apps ask for, and for printing. What they do is missing then. We also measured this setting alone, in earlier sessions on 20 December, three starts each:

| Session and setting | Median | Every start, in seconds |
|---|---|---|
| First, all speed settings off | 46.0 | 45.6, 46.0, 52.5 |
| First, only this one on | 24.6 | 21.4, 24.6, 26.9 |
| First, the others on as well | **9.0** | 8.7, 9.0, 9.5 |
| Second, all speed settings off | 45.8 | 44.3, 45.8, 52.7 |
| Second, only this one on | 20.8 | 20.4, 20.8, 24.4 |

A third session on 20 December gave 46.5 s with all speed settings off and 26.2 s with only this one on (medians of three starts). It is not in the table, because seven of the changes could not be undone after each start with this setting on. A fourth set of settings in the first session (median 23.9 s) was not kept.

Our own compile step ran in all starts of the table except those with the others on as well. In the comparison of our newer settings, both sides had this setting on, so it plays no part in 12.4 s → 6.95 s. All 25 names are in the list below.

**Without this setting, the others also save a lot of time.** The two effects overlap, so neither has a fixed share. In the night of 19 to 20 December we measured the others on and this one off, with an older build. These times end with Chrome's first picture:

| Setting | Median | Every start, in seconds |
|---|---|---|
| All speed settings off | 53.6 | 49.6, 57.6 |
| All on except this one | 18.7 | 14.0, 18.7, 18.7 |
| All on except this one and one more | 24.3 | 17.7, 24.3, 24.4 |

Counted in the same way, the medians of the first session above were 46.0 s with all off, 24.6 s with only this one on and 8.6 s with all on. In the older session, our own compile step ran only with all settings off.

On 23 December we measured two larger sessions with newer builds: 72 starts in 6 settings. They had no starts with the speed settings off, so there is no multiple for them. Chrome's message is not counted here either. It was still there at the end in 65 of the 70 starts in which a page appeared (34 of 35 in A, 31 of 35 in B). If you wait until it has gone, the six settings lie closer together: medians of about 11.5 to 13.0 s instead of 8.6 to 11.6 s. That is an estimate, because in some starts the recording ends before it goes.

| Session and setting | Limit on background processes | Median | Every start, in seconds |
|---|---|---|---|
| A, that day's build | off | 10.3 (11 starts) | 6.74, 8.89, 12.21, 10.47, no page, 12.31, 10.33, 11.10, 10.82, 5.16, 9.24, 9.16 |
| A, with our faster path for system calls | off | **8.6** | 8.77, 9.91, 9.13, 5.91, 9.59, 6.50, 7.45, 4.93, 8.16, 9.54, 9.45, 8.53 |
| A, with Chrome's page processes always from our own pool | off | 10.6 | 11.36, 12.22, 8.67, 8.83, 9.88, 10.75, 9.67, 10.62, 11.63, 10.02, 10.61, 11.17 |
| B, that day's build | off | 11.1 (11 starts) | 11.81, no page, 9.67, 10.55, 11.66, 12.34, 13.59, 10.25, 10.55, 11.13, 12.74, 11.10 |
| B, that day's build | on, Android's default | 11.6 | 13.72, 10.34, 11.20, 12.54, 11.33, 11.15, 13.40, 14.23, 10.22, 11.85, 10.77, 12.28 |
| B, with a reserve of processes prepared in advance; not adopted, because the login became slower | on | 10.4 | 9.54, 10.60, 8.17, 7.37, 10.49, 10.40, 11.73, 9.59, 10.91, 9.41, 11.24, 11.36 |

Later on 23 December we compared our newer settings with our own earlier ones, taking turns, with Android's limit on background processes on. First Chrome start after boot, from launch command to the finished example.com page: median 12.4 s → 6.95 s against our own earlier settings, 20 pairs of runs. First text on screen: 11.8 s → 6.9 s, faster in 19 of 20. Chrome's message is not counted here either. At the end it was still there in 13 of the 20 starts with our earlier settings and in all 20 with the newer ones. If you wait until it has gone, most of the gain disappears: about 13.1 s → 11.6 s. That is an estimate, because most of the recordings with the newer settings end before it goes.

| Finished page | Median | Every start, in seconds |
|---|---|---|
| Our earlier settings | 12.4 | 9.67, 14.08, 12.86, 9.50, 11.59, 12.54, 12.28, 10.68, 12.27, 13.03, 11.43, 11.42, 12.10, 18.25, 13.55, 16.98, 13.30, 18.26, 12.12, 14.70 |
| Our newer settings | **6.95** | 9.01, 5.96, 6.87, 6.04, 9.17, 6.22, 7.64, 7.45, 6.50, 9.11, 7.27, 6.94, 7.38, 6.96, 6.64, 9.17, 6.26, 6.45, 5.80, 7.22 |

In the start of 7.38 s, too, the recording ended before the whole page could be seen, so it took at least that long. The median stays the same.

- **Compare within one session only.** The builds of 20 December, 22 December and the night after it are three different ones, and those of the later sessions of 23 December are newer again. Within the two larger sessions, compare A with A and B with B.
- **Android's limit on background processes** was in force in the two settings marked "on" and in the comparison of our newer settings. On 20 December it was not being enforced; on 22 December, in the night after it and in the other settings of 23 December it was switched off. With the limit on, 12 starts were about as fast as without it (medians 11.6 and 11.1 s), and the limit ended none of our processes. In one test with everything open and then 21 minutes in the background, the limit again ended none of them, the desktop was back in 0.7 s, and page, touch, keys and files worked. Android had ended some programs inside for lack of memory, among them the Terminal with its open shell. While the app is in the background, Android pauses it, so programs inside do not keep working there.
- **In 2 of the 72 starts no page appeared.** In one of them, the system process of Googlebook OS had crashed.
- **Chrome was already compiled on that tablet.** On a new installation, that is so from about one minute after the setup.
- **The 25 packages that this setting switches off:** `com.google.android.tts`, `com.android.keychain`, `com.google.android.healthconnect.controller`, `com.google.android.apps.restore`, `com.google.ambient.streaming`, `com.google.android.apps.aiwallpapers`, `com.google.android.configupdater`, `com.android.printspooler`, `com.google.android.as`, `com.google.android.as.oss`, `com.google.android.desktop.alai`, `com.google.android.adservices.api`, `com.google.android.ondevicepersonalization.services`, `com.google.android.federatedcompute`, `com.google.android.partnersetup`, `com.google.android.apps.setupwizard.searchselector`, `com.android.providers.partnerbookmarks`, `com.android.localtransport`, `com.android.devicelockcontroller`, `com.android.devicediagnostics`, `com.android.dynsystem`, `com.android.traceur`, `com.google.android.desktop.repairmode`, `com.qti.diagservices`, `com.qualcomm.qti.services.systemhelper`. The same setting stops the Play Store and Settings before the login; they start when something opens them. In the newest session with this setting (23 December) printing (`com.android.printspooler`) stayed on, so 24 were switched off.
- **Chrome wrote logs while we measured.** On 22 December, in the night after it and in the comparison of our newer settings, Chrome also wrote a network log and a startup trace, and its developer access was on so that we could read its own timings. In the comparison of our newer settings (12.4 to 6.95 s), Chrome also ran with the renderer setting that our app makes (`--javaless-renderers=disabled`). The starts of 20 December ran without the log and the trace, with developer access on. All of this was the same on both sides.
- **The two larger sessions of 23 December** ran with the network log, the startup trace and developer access too. For the start in B in which no page appeared, there is no record of this. The renderer setting was on in all of B. In A it was on only in the row with Chrome's page processes always from our own pool; it is what sets that row apart. Without that setting Chrome decides for itself, and in the other two rows of A it chose our pool in 9 of 12 starts each.

<a id="late-keys"></a>
### Typing right after a tap

Do keys typed right after a tap into a text field arrive in the right place? We tested this on 24 December, on an Android emulator, not on the tablet. A tool taps, waits 0.06, 0.2 or 0.6 s, and types much faster than a person, with one key event every 5 ms, as from a hardware keyboard. A try is right if a web server received exactly what was typed.

| What the tool does after the tap | Right on the first build | Right on the second build |
|---|---|---|
| Types seven letters, taps into the next field, waits again, types seven more, presses Enter | 8 of 24 | 42 of 42 |
| Types an address, presses Enter and taps into the page at once | 12 of 24 | 42 of 42 |
| Types an address and presses Enter | 24 of 24 | 42 of 42 |

- **The builds:** three test builds of our app; none of them can be downloaded. The first is a little newer than the one in the two sessions of 23 and 24 December with the speed settings off and on. The code that passes on keys and taps is the same in both, but we have not run this test on the older one. The second and the third are later and have new code for keys and taps, the same in both; the third differs from the second in other parts. The table counts all tries of two runs, both with the first and the second build.
- **What went wrong on the first build:** while Android's keyboard program is opening, this build keeps keys back, but not taps. So a tap can overtake the keys. We saw keys come 2.5 s late; that is not an upper limit. With two fields, the letters for the first one landed in the second in all 16 tries with a wait of 0.06 or 0.2 s; with 0.6 s, all 8 were right. With the tap into the page, the address did not open in 12 tries, 2 of them with a wait of 0.6 s.
- **Another test on the first build:** the tool types an address, presses Enter, taps the address bar again about a second later, waits until the address bar takes input, at least 0.8 s, and types a second address. The second address did not open in 2 of 5 rounds, and in 2 of 3 with other settings, because the first Enter had been kept back and came too late. Once the browser searched for the first address with one letter of the second behind it. This was set off by a check that our start script makes once a second, up to 20 times after a start. In the build of the two sessions that check was blocked; the second build no longer has it. There the second address opened in all 12 rounds, 5 of them with other settings.
- **Keys still wait on the later builds:** the second and the third build also keep keys back while the keyboard program is opening, by design for about a second if nothing ends the wait earlier. So a key can still come late.
- **A key in the same instant as the tap:** without a wait, the first key comes 0.035 s after the finger touches the screen, and most tries still go wrong: 1 of 24 was right on the first build, 18 of 42 on the second. On the second build the first letter got lost once; in the other 23 wrong tries the address did not open. On the first build, one letter came 41 times too many in 4 tries. At first these tries were part of our rule for a pass; after the very first run we took them out of it and count them separately.
- **Chrome just started:** the tool started Chrome, tapped the address bar 0.25 s after its window appeared, and typed 0.1 or 0.8 s later. 18 of 20 were right on the third build and 9 of 10 on the first. In the others the address bar had let go of the tap before the first letter. On the third build every address that opened was asked for within 0.4 s after Enter; on the first, 5 of 9 took 1.6 to 2.4 s. In a short trial before that, 1 of 2 was right on the third build. With a tap 0.015 s after the window appeared, every word was lost on both builds (20 and 10 starts); on the third build also at 0.06 and 0.12 s (2 starts each).
- **A build between the first and the second** went wrong in 3 of 36 tries, all with a wait of 0.06 s and the tap into the page. It is not in the table.
- **People type more slowly.** We did not measure how often this happens to a person.

## Mac

The official arm64 image runs in a virtual machine, in the window of an app that [`mac/setup.sh`](../mac/README.md#quick-start) builds. From opening the app to the login screen it takes 2.75 s (2.73 to 2.84); with all five changes switched off it takes 18.06 s (17.91 to 18.30). Closing the window pauses the machine and keeps it in memory for a while. Opening the app again then brings the lock screen after 0.20 s, with and without the changes. What each change saves: [mac/README.md](../mac/README.md#why-it-starts-faster)

Conditions: 23 December 2026, one Mac mini with an Apple M6, 24 GB of memory and macOS 27.0. macOS opened the app, as after a double-click, with the app's own settings: 4 GB of memory for the virtual machine, 6 processors, the Mac's resolution (1920x1080). Every start was from off, without a saved state. The disk had been set up before (setup wizard done, PIN set) and started three times with these settings, and its files were in the Mac's cache. Both versions took turns, and no run was left out. The app was built on another Mac and copied. [Every run](../showcase/results/2026-12-23-mac-default-settings.json)

- **After these runs** the app changed once more: keys pressed with Command, and one sentence in a question from macOS. Measured again: 2.70 to 2.75 s in three starts; one more is left out because the Mac was short of memory. The 18.06 s were not measured again.
- **The first start** of a newly copied app took 5.70 s, measured once. On a disk that came straight from the setup, the first three starts took 3.25, 2.68 and 2.47 s (24 December, the same model of Mac and the same settings, one start each on the same disk; between the second and the third, another program copied files for about 4 seconds; [raw data](../showcase/results/2026-12-24-mac-film-starts.json)). Three other first starts that day, each on a fresh copy of that disk, took 3.6 to 3.9 s; the recorder ran during two of them, while another program copied files. The first start after a restart of the Mac was never measured.
- **An earlier version of the app,** started by a test tool with 6 GB and 1280x800, took 2.38 s, and 17.76 s with our changes switched off. [Every run](../showcase/results/2026-12-23-mac-start.json)

## PC

What works on PC hardware, and how each point was checked, is in the [status table of the PC manual](PC.en.md#status-kano-hardware).
