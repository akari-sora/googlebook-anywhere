# Googlebook Anywhere v0.3.7 (未發布)

<!-- release-status: unreleased -->

## 中文

這一版還沒有發布。以下是草稿：v0.3.6 已知的六個更新限制，這一版要處理。每一項後面寫明目前進度，發布前刪掉。

- **開機分割區的目錄表（FAT）寫到一半就斷電。** 再跑一次更新可能停住不動或被拒絕。（已合併，只在合成的小磁碟上測過）
- **進度檔 `/gbos/update-state.txt` 損壞。** 之後每次更新都被拒絕，就算系統開得起來。（已合併，只在合成的小磁碟上測過）
- **更新的最後一刻斷電：新選單已經寫好，進度檔還沒刪掉。** 新版本會啟動，也正常，但下一次從隨身碟更新時，會寫到正在使用的那一份，而不是比較舊的那一份。更新照樣會正確完成；若中途又停下，啟動的是較舊的版本。v0.2.0 到 v0.3.6 都是這樣。（已合併，只在合成的小磁碟上測過）
- **開機分割區只放得下一個版本，而選單上只剩「previous version」。** 更新會先移除唯一還能啟動的那一項。（已合併，只在合成的小磁碟上測過）
- **移除舊的開機項目之後、刪掉它們的檔案之前停下。** 全新安裝留下的 `/initrd.img` 會一直佔著開機分割區的空間，沒有其他影響。（已合併，只在合成的小磁碟上測過）
- **更新中途停下後，改裝比較舊的 Google 組建。** 新版本可能已經開過機、升級過你的資料，v0.3.6 有時仍會讓較舊的裝進去，之後可能無法啟動。現在會拒絕；由 v0.3.6 做到一半的更新也一樣。還有一個例外，見下面的限制。v0.3.6 沒有記下新版本從哪一刻起可以開機，所以這種磁碟有時在新版本還不能開機時就會拒絕。把同一個更新再跑一次就會寫完。（已合併，只在合成的小磁碟上測過）

**更新仍有的限制：**

- **更新會刪掉不屬於 Googlebook 的開機項目。** 你，或你另外安裝的系統，在 Googlebook 的開機分割區（ESP）加過的項目，更新會刪掉，事先不會提醒你；通常連它啟動的 kernel 和 initramfs 也會一起刪掉。v0.2.0 起都是這樣。改用全新安裝也避不開：它會清掉整個磁碟。沒有另外加過項目的人不受影響，我們的安裝程式不會加。每次更新前先備份，更新後放回去，步驟見 docs/UPGRADE.md「你自己加的開機項目」。
- 複製我們的項目來改的人，更新前請先備份並刪掉那份複本。它的檔名連 `.conf` 有 14 個字元以上、不只一份，或這顆碟最初裝的是 v0.1.0 時，更新途中斷電可能讓這顆碟的選單哪個版本都開不起來（一份 `googlebook-nosound.conf`：模擬的 560 個斷電點裡有 26 個；先刪掉就是 0 個）。把同一個更新再跑一次就能開機。
- 以上都只在合成的小磁碟映像上測過，還沒有在實機上做過斷電測試。會謊報「已寫入」的磁碟與壞軌不在測試範圍內。
- 開機分割區只放得下一個版本時，更新中途有一段時間，這顆碟自己的選單哪個版本都開不起來。這時斷電，把同一個更新再跑一次就會寫完，`/data` 不受影響。
- 開機分割區放得下兩個版本時，極少數情況下斷電後這顆碟自己的選單也會哪個版本都開不起來（模擬的 29,354 次斷電裡有 160 次，都發生在寫入「(previous version)」選單項目時）。內建碟：在安裝碟上再選一次「Update Googlebook on the internal disk」；USB 碟：在寫它的那台電腦上把同一個更新再跑一次。跑完就能開機，`/data` 不受影響。
- 更新只修理它自己會寫的檔案。開機分割區的其他檔案壞了，或分割區大小的紀錄前後不一致時，更新會拒絕，並說明原因：要在另一台 Linux 上用 `fsck.fat` 檢查，或重新安裝（資料會不見）。
- 更新停在「只有安裝碟的選單能啟動新版本」的時候，如果開機分割區接著又損壞，而且剛好讓 `/gbos`、`/gbos/b`（或 `/gbos/a`）資料夾或其中的 `release.txt` 看起來像被刪掉或改了名字，較舊的 Google 組建就不會被拒絕。測試的 182 種損壞裡有 5 種是這樣。所以更新中途停下時，先把同一個更新跑完。

### Android 裡不能用 USB 隨身碟、SD 卡與第二顆 NVMe

用這一版建出的映像，Android 裡看不到 USB 隨身碟、SD 卡和第二顆 NVMe，不能拿來當外接儲存。上面的資料不會被動到。eMMC 也一樣：內建碟是 eMMC 的電腦，Android 不再掛載它，也不會提示格式化。

這是為了保護電腦上原有的碟：先前的映像可能把它當成外接儲存，並提示格式化。用 Linux 維護隨身碟安裝與更新不受影響。

還沒有在任何裝置上試過。已確認兩個支援的 Google 組建裡，原本的三個磁碟區管理項目都會被移除。

> **Google 對映像的條款**。Google 的[下載頁面](https://developers.google.com/googlebook)寫著：“Recovery image files are provided solely for use on your personal or organization-managed Googlebook devices and may not be disassembled, decompiled, reverse engineered, modified, or redistributed except as expressly permitted by the license terms accompanying your device.”（我們的翻譯：復原映像檔（recovery image）僅供在你個人的、或由組織管理的 Googlebook 裝置上使用；除非裝置隨附的授權條款明文允許，否則不得反組譯、反編譯、進行逆向工程、修改或再散布。）同一頁還寫明，下載和使用這套軟體須遵守 [Google 服務條款](https://policies.google.com/terms)和 [Google 隱私權政策](https://policies.google.com/privacy)。本專案不含 Google 復原映像裡的任何檔案，也沒有取得 Google 的許可。請自行閱讀條款，並判斷你是否可以這樣使用這個映像。

## English

This version is a draft. It is meant to deal with six known limits of updates in v0.3.6. Each item says how far it is; that part goes before the release.

- **A power cut in the middle of a write to the boot partition's tables (FAT).** Another run of the update may hang or be refused. (merged, tested on small synthetic disks only)
- **A damaged progress file `/gbos/update-state.txt`.** Every later update is refused, even when the system starts. (merged, tested on small synthetic disks only)
- **A power cut at the last moment of an update: the new menu is written, the progress file is not deleted yet.** The new version starts and works, but the next update from the stick writes over the copy in use instead of the older one. That update still ends correctly; if it stops halfway, the older version starts. This is so in v0.2.0 to v0.3.6. (merged, tested on small synthetic disks only)
- **A boot partition with room for one version only, with nothing but "previous version" left on the menu.** The update first removed the one entry that still started. (merged, tested on small synthetic disks only)
- **A stop after the old boot entries are removed and before their files are.** The `/initrd.img` of a fresh installation keeps its space on the boot partition for good; nothing else is affected. (merged, tested on small synthetic disks only)
- **An older Google build after an update that stopped partway.** The new version may have started already and upgraded your data, and v0.3.6 sometimes let the older one in all the same; it may then not start. Now it is refused, also when v0.3.6 left the update unfinished. One gap is left, see the limits below. v0.3.6 did not record from when on the new version can start, so on such a disk the older one is sometimes refused before that. Running the same update again finishes it. (merged, tested on small synthetic disks only)

**Remaining limits of updates:**

- **An update deletes boot entries that do not belong to Googlebook.** An entry that you, or another system you installed, added to Googlebook's boot partition (ESP) is deleted without warning you, and usually also the kernel and initramfs it starts. This has been so since v0.2.0. A fresh installation does not avoid it: it erases the whole disk. If nothing was added there, you are not affected; our installer adds no such entry. Save them before every update and put them back afterwards; the steps are in docs/UPGRADE.en.md, "Boot entries you added yourself".
- If you made a changed copy of one of our entries, save it and delete it before the update. When its file name has 14 or more characters including `.conf`, when there is more than one copy, or when the disk was first installed with v0.1.0, a power cut during the update can leave this disk's menu with no version that starts (one `googlebook-nosound.conf`: 26 of 560 simulated power cuts; none when it was deleted first). Running the same update again makes the disk start again.
- All of this was tested on small synthetic disk images only, not yet with a power cut on real hardware. Disks that say "written" when it is not, and bad sectors, are not covered.
- When the boot partition holds only one version, the disk's own menu starts neither version for a while during the update. After a power cut at that time, running the same update again finishes it, and `/data` is not affected.
- In rare cases the disk's own menu starts neither version after a power cut although the boot partition has room for both (160 of 29,354 simulated power cuts, all while the "(previous version)" entries are written). For an internal disk, choose "Update Googlebook on the internal disk" on the installer stick again; for a USB stick, run the same update again on the computer that wrote it. After that the disk starts again, and `/data` is not affected.
- An update repairs only the files that it writes itself. When another file on the boot partition is damaged, or the partition's records of its own size contradict each other, the update refuses and says why: check the partition with `fsck.fat` from another Linux system, or install again (the data is lost).
- When an update stopped while only the installer stick's menu could start the new version, and the boot partition is then damaged in such a way that the folder `/gbos` or `/gbos/b` (or `/gbos/a`), or the `release.txt` in it, looks deleted or renamed, an older Google build is not refused. That was so with 5 of the 182 kinds of damage that were tested. So finish an update that stopped before you do anything else.

### No USB sticks, SD cards or second NVMe disk inside Android

In images built from this version, Android does not show USB sticks, SD cards or a second NVMe disk, so they cannot be used as external storage. The data on them is not touched. The same goes for eMMC: on computers whose internal disk is eMMC, Android no longer mounts it or offers to format it.

This protects the disks that are already in the computer: earlier images could show such a disk as external storage and offer to format it. Installing and updating with the Linux maintenance stick are not affected.

It has not been tried on any device yet. For both supported Google builds we checked that all three original volume-manager entries are removed.

> **Google's terms for the image.** Google's [download page](https://developers.google.com/googlebook) says: "Recovery image files are provided solely for use on your personal or organization-managed Googlebook devices and may not be disassembled, decompiled, reverse engineered, modified, or redistributed except as expressly permitted by the license terms accompanying your device." The page also says that downloading and using the software is subject to the [Google Terms of Service](https://policies.google.com/terms) and the [Google Privacy Policy](https://policies.google.com/privacy). This project contains no file from Google's recovery image and has no permission from Google. Read the terms and decide for yourself whether you may use the image this way.
