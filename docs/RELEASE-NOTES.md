# Googlebook Anywhere v0.3.7

<!-- release-status: released -->

## 中文

這一版修好保留資料的更新：不再刪掉不屬於 Googlebook 的開機項目，也更耐得住斷電。沒有新的機型支援。

**已知問題：在部分電腦上，整台電腦可能突然凍結（v0.2.0 到 v0.3.7）。** 受影響的是使用簡易畫面驅動程式（`gbos_efifb`）的映像：`generic-x86`、`rog-ally`，以及 `amd-hx370` 的預設開機項目。`kano` 不使用它。畫面停住、滑鼠和鍵盤都沒有反應時，請按住電源鍵直到關機，再重新開機。還沒存檔的內容會不見，凍結前一兩分鐘內才存的檔案也可能遺失或損壞。修好之前請常存檔，重要的檔案另外留一份在別的地方。這是我們自己的驅動程式的錯誤。目前只在模擬的電腦上看過，還沒有在實體電腦上看過。修正正在測試。[詳細說明](https://gitlab.com/aa22396584/googlebook-anywhere/-/blob/main/docs/TROUBLESHOOTING.md#在一般-pc-上整台電腦突然凍結)

**先更新工具，再更新系統。** 這次的修正都在更新程式裡。更新程式來自你電腦上的這份專案，或安裝碟，不是來自已經安裝的系統。所以更新前請先 `git pull`；更新內建碟之前，請用這一版重做安裝碟。舊的專案或舊的安裝碟，跑的還是舊的更新程式。

**更新不再刪掉不屬於 Googlebook 的開機項目。** v0.2.0 到 v0.3.6 的更新程式會刪掉你，或你另外安裝的系統，在 Googlebook 的開機分割區（ESP）加過的項目，事先不會提醒你。現在這些項目和它們啟動的檔案都原封不動，更新會列出它們的名字。以前已經被刪掉的，這一版救不回來。

有三種情況，更新會在寫入任何東西之前停下，並說明怎麼做：

- 開機選單的預設項目不是我們的。
- 你的項目會啟動這次更新要換掉的檔案或版本。
- 你的項目用了我們的名字，例如 `lapis-quiet+3.conf`。

後兩種情況，更新會印出可以直接照打的指令，把那個項目存起來、從選單上拿掉。更新內建碟時，安裝碟上沒有命令列：請先拍下畫面，再到另一套 Linux 上照打。做法和其他細節：[你自己加的開機項目](https://gitlab.com/aa22396584/googlebook-anywhere/-/blob/v0.3.7/docs/UPGRADE.md#你自己加的開機項目)。

**更新途中斷電。**

- 開機選單的資料夾滿了、需要變大時斷電，v0.3.6 以前（含）可能讓這顆碟的選單哪個版本都開不起來。現在更新會先一步一步把資料夾變大，再動選單。開機分割區放得下兩個版本時，模擬的 28,723 個斷電點裡，沒有一個讓這顆碟自己的選單變成這樣；同樣的測試，v0.3.6 的 32,525 個裡有 108 個。模擬的是整個磁區沒寫進去，不包括磁區寫壞。
- 開機分割區的目錄表（FAT）或進度檔 `/gbos/update-state.txt` 只寫了一半時，再跑一次更新會自己找出來並修好，不再停住不動；只有下面「更新仍有的限制」寫的情況才會拒絕。
- 新選單已經寫好、進度檔還沒刪掉時斷電，下一次更新不再寫到正在使用的那一份。
- 開機分割區只放得下一個版本，而選單上只剩「(previous version)」時，更新不再先移除唯一還能啟動的那一項。
- 更新停下之後，不再有舊的 `/initrd.img` 一直佔著開機分割區的空間。
- 更新停下之後，比那個版本舊的 Google 組建會被拒絕，因為新版本可能已經升級過你的資料。由 v0.3.6 以前（含）的更新程式做到一半的也一樣：它沒有記下新版本從哪一刻起可以開機，所以有時在新版本還不能開機時就會拒絕。把同一個更新再跑一次就會寫完。

**安裝與建置。**

- 從安裝碟裝到內建碟時，映像裡是零、碟上也已經是零的地方不再重寫。寫完一樣從碟上讀回比對。
- 建置前設定 `GBOS_CACHE=<資料夾>`，同一台電腦的多個工作目錄就共用一份 7.7 GB 的復原映像，只下載一次。

**自己改過開機項目的人，請留意：**

- 直接改在我們的項目裡的內容，每次更新都會重寫。想保留就複製一份，取自己的名字。
- 複製我們的項目改成的，更新之後啟動的是上一個版本；再下一次更新會停下，直到你拿掉那份複本。開機分割區只放得下一個版本時，第一次更新通常就會停下。更新完成後，請從新的 `lapis-quiet.conf` 重新複製再改。
- `loader.conf` 只有預設項目那一行會改，你加的其他行會留著。

**更新仍有的限制：**

- 開機分割區只放得下一個版本時，更新中途可能有一段時間，這顆碟自己的選單哪個版本都開不起來，例如新版換了核心的時候。從安裝碟更新內建碟，不必另外加選項；USB 碟要加 `--without-fallback` 才會更新，沒加就拒絕。這時斷電，請把同一個更新再跑一次：內建碟在安裝碟上再選一次「Update Googlebook on the internal disk」，USB 碟在寫它的那台電腦上再跑一次。跑完就能開機，`/data` 不受影響。
- 更新停在一半，而你把自己的項目設成預設時，更新會繼續做完，並在最後印出原來那一行，讓你放回去。如果又在寫完 `loader.conf` 之後斷電，那一行就不會再印出來。更新前請先記下你的預設項目。
- 在開機選單上按 `d` 設的預設項目，存在電腦的韌體裡，更新程式看不到。對「(previous version)」按過 `d` 的話，更新後啟動的仍是「(previous version)」，但那已經是另一個版本：更新前最新的那一個；你原本在用的那個已經被換掉。更新前請到最新的項目上再按一次 `d`。如果是因為最新的版本不能用，才改用上一個版本，請先執行 `rollback`，再對沒有「(previous version)」的項目按 `d`，然後才更新。
- 開機分割區損壞時，修理會丟掉本身已經壞掉的開機項目檔，你自己加的也一樣，`plan` 會先列出來。
- 除此之外，更新只修理它自己會寫的檔案。開機分割區的其他檔案壞了，或分割區大小的紀錄前後不一致時，更新會拒絕並說明原因：要在另一台 Linux 上用 `fsck.fat` 檢查，或重新安裝（資料會不見）。
- 更新停在只有安裝碟的選單能啟動新版本的時候，如果開機分割區接著又損壞，較舊的 Google 組建有時不會被拒絕。所以更新中途停下時，請先把同一個更新跑完，再安裝別的版本。
- 會謊報「已寫入」的磁碟與壞軌，不在測試範圍內。

### Android 裡不能用 USB 隨身碟、SD 卡與第二顆 NVMe

用這一版建出的映像，Android 裡看不到 USB 隨身碟、SD 卡和第二顆 NVMe，不能拿來當外接儲存。上面的資料不會被動到。eMMC 也一樣：內建碟是 eMMC 的電腦，Android 不再掛載它，也不會提示格式化。

這是為了保護電腦上原有的碟：先前的映像可能把它當成外接儲存，並提示格式化。用 Linux 維護隨身碟安裝與更新不受影響。

這項修改還沒有在任何裝置上試過。已確認兩個支援的 Google 組建裡，原本的三個磁碟區管理項目都會被移除。

### 測試狀態

- **這一版還沒有在實體電腦上安裝或更新過。**
- 更新程式在小型合成磁碟上測試：在更新的每一步模擬斷電，再從那個狀態把更新跑完。
- 開機選單在虛擬機裡實際啟動了 74 次，用的是虛擬機的 UEFI 韌體（OVMF）和映像裡同一版的 systemd-boot，核心則用一個小測試程式代替。結果都符合預期：更新兩次之後，新版本、上一個版本和另一套系統的項目都能啟動；第一次更新在選定的四個位置中斷後，舊版本和另一套系統也能啟動。這不能代替實體電腦，也沒有啟動 Android。
- 沒有測試：真實磁碟上的真實斷電，以及安全開機（Secure Boot）。

> **Google 對映像的條款**。Google 的[下載頁面](https://developers.google.com/googlebook)寫著：“Recovery image files are provided solely for use on your personal or organization-managed Googlebook devices and may not be disassembled, decompiled, reverse engineered, modified, or redistributed except as expressly permitted by the license terms accompanying your device.”（我們的翻譯：復原映像檔（recovery image）僅供在你個人的、或由組織管理的 Googlebook 裝置上使用；除非裝置隨附的授權條款明文允許，否則不得反組譯、反編譯、進行逆向工程、修改或再散布。）同一頁還寫明，下載和使用這套軟體須遵守 [Google 服務條款](https://policies.google.com/terms)和 [Google 隱私權政策](https://policies.google.com/privacy)。本專案不含 Google 復原映像裡的任何檔案，也沒有取得 Google 的許可。請自行閱讀條款，並判斷你是否可以這樣使用這個映像。

## English

This release repairs updates that keep your data: they no longer delete boot entries that do not belong to Googlebook, and they are more robust against a power cut. It adds no new models.

**Known problem: on some computers the whole machine can suddenly freeze (v0.2.0 to v0.3.7).** Affected are images that use the simple screen driver (`gbos_efifb`): `generic-x86`, `rog-ally` and the default boot entry of `amd-hx370`. `kano` does not use it. When the picture stops and the mouse and keyboard no longer react, hold the power button until the computer is off, then start it again. Anything not saved yet is lost, and files saved in the last minute or two before the freeze can be missing or damaged as well. Until this is repaired, save often and keep a copy of important files somewhere else. The fault is in our own driver. We have seen it only in an emulated PC, not on a real one so far. A repair is being tested. [Details](https://gitlab.com/aa22396584/googlebook-anywhere/-/blob/main/docs/TROUBLESHOOTING.en.md#on-a-regular-pc-the-whole-computer-suddenly-freezes)

**Update the tools first, then the system.** All of these repairs are in the updater. The updater comes from your copy of this project or from the installer stick, not from the system that is installed. So run `git pull` before an update, and make the installer stick again with this version before you update an internal disk. An old copy or an old stick still runs the old updater.

**An update no longer deletes boot entries that do not belong to Googlebook.** The updaters of v0.2.0 to v0.3.6 delete, without warning you, entries that you, or another system you installed, added to Googlebook's boot partition (ESP). Now these entries and the files they start stay exactly as they are, and the update lists them by name. Entries that were deleted before do not come back with this version.

In three cases the update stops before it writes anything and says what to do:

- The boot menu's default entry is not one of ours.
- Your entry starts a file or a version that this update has to replace.
- Your entry has one of our names, for example `lapis-quiet+3.conf`.

In the last two cases it prints commands that you can type as they stand; they save the entry and take it off the menu. When you update an internal disk, the installer stick has no command line: take a photo of the screen and type them on another Linux system. What to do, and the details: [Boot entries you added yourself](https://gitlab.com/aa22396584/googlebook-anywhere/-/blob/v0.3.7/docs/UPGRADE.en.md#boot-entries-you-added-yourself).

**Power cuts during an update.**

- When the folder of the boot menu was full and had to grow, a power cut at that moment could, up to v0.3.6, leave this disk's menu with no version that starts. Now the update first makes the folder longer, step by step, and only then changes the menu. With room for two versions on the boot partition, none of 28,723 simulated power cuts left the disk's own menu like that; in the same test with v0.3.6, 108 of 32,525 did. In the simulation whole sectors are missing; damaged sectors are not part of it.
- When the boot partition's tables (FAT) or the progress file `/gbos/update-state.txt` are only half written, another run of the update finds and repairs that by itself. It no longer hangs, and it refuses only in the cases under "Remaining limits of updates" below.
- After a power cut when the new menu is written and the progress file is not deleted yet, the next update no longer writes over the copy in use.
- When the boot partition holds only one version and only "(previous version)" is left on the menu, the update no longer begins by removing the one entry that still starts.
- After an update that stopped, an old `/initrd.img` no longer keeps its space on the boot partition for good.
- After an update that stopped, a Google build older than that version is refused, because the new version may have upgraded your data already. This includes updates that v0.3.6 or an earlier updater left unfinished. Those did not record from when on the new version can start, so the older build is sometimes refused before that. Running the same update again finishes it.

**Installing and building.**

- When the installer stick installs to the internal disk, places that are zero in the image and already zero on the disk are not written again. Everything is still read back from the disk and compared.
- Set `GBOS_CACHE=<folder>` before you build, and all work directories on that computer share one copy of the 7.7 GB recovery image, downloaded once.

**If you changed boot entries yourself:**

- Changes made inside our own entries are written over by every update. To keep them, make a copy with a name of its own.
- A copy of one of our entries that you changed starts the previous version after the update. The update after that stops until you remove the copy. When the boot partition holds only one version, usually the first update already stops. After the update, copy the new `lapis-quiet.conf` again and change that.
- In `loader.conf` only the line with the default entry changes. Other lines that you added stay.

**Remaining limits of updates:**

- When the boot partition holds only one version, the disk's own menu can start neither version for a while during the update, for example when the new version has a new kernel. From the installer stick, an internal disk is updated without an extra option; a USB disk is updated only with `--without-fallback` and refused without it. After a power cut at that time, run the same update again: for an internal disk, choose "Update Googlebook on the internal disk" on the installer stick again; for a USB disk, run it on the computer that wrote it. After that the disk starts again, and `/data` is not affected.
- If an update stopped partway and you then made your own entry the default, the update goes on, and at the end it prints your old line so that you can put it back. If the power goes again after `loader.conf` is written, that line is not printed any more. Write down your default entry before an update.
- A default set with the key `d` in the boot menu is stored in the computer's firmware, where the updater cannot see it. If you pressed `d` on "(previous version)", the computer still starts "(previous version)" after an update, but that is another version now: the one that was the newest before the update. The version that you were using has been replaced. Press `d` on the newest entry before you update. If you use the previous version because the newest one does not work, run `rollback` first, press `d` on the entry without "(previous version)", and only then update.
- When the boot partition is damaged, the repair drops entry files that are damaged themselves, yours too; `plan` lists them first.
- Apart from that, an update repairs only the files that it writes itself. When another file on the boot partition is damaged, or the partition's records of its own size contradict each other, the update refuses and says why: check the partition with `fsck.fat` from another Linux system, or install again (the data is lost).
- When an update stopped while only the installer stick's menu could start the new version, and the boot partition is damaged after that, an older Google build is sometimes not refused. So finish an update that stopped before you install any other version.
- Disks that say "written" when it is not, and bad sectors, are not covered by the tests.

### No USB sticks, SD cards or second NVMe disk inside Android

In images built from this version, Android does not show USB sticks, SD cards or a second NVMe disk, so they cannot be used as external storage. The data on them is not touched. The same goes for eMMC: on computers whose internal disk is eMMC, Android no longer mounts it or offers to format it.

This protects the disks that are already in the computer: earlier images could show such a disk as external storage and offer to format it. Installing and updating with the Linux maintenance stick are not affected.

This change has not been tried on any device yet. For both supported Google builds we checked that all three original volume-manager entries are removed.

### Test status

- **This version has not been installed or updated on a real computer yet.**
- The updater was tested on small synthetic disks: a power cut was simulated in every step of the update, and the update was then run to its end from that state.
- The boot menu was started 74 times in a virtual machine, with the virtual machine's UEFI firmware (OVMF), the same version of systemd-boot as in our images, and a small test program in place of the kernel. Every start was as expected: after two updates the new version, the previous version and the other system's entries all start; after the first update was stopped at four chosen places, the old version and the other system start. This does not replace a real computer, and Android was not started.
- Not tested: a real power cut on a real disk, and Secure Boot.

> **Google's terms for the image.** Google's [download page](https://developers.google.com/googlebook) says: "Recovery image files are provided solely for use on your personal or organization-managed Googlebook devices and may not be disassembled, decompiled, reverse engineered, modified, or redistributed except as expressly permitted by the license terms accompanying your device." The page also says that downloading and using the software is subject to the [Google Terms of Service](https://policies.google.com/terms) and the [Google Privacy Policy](https://policies.google.com/privacy). This project contains no file from Google's recovery image and has no permission from Google. Read the terms and decide for yourself whether you may use the image this way.
