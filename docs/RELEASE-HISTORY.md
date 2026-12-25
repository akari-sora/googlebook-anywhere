# Googlebook Anywhere release history

# Googlebook Anywhere v0.3.7

## 中文

這一版修好保留資料的更新：不再刪掉不屬於 Googlebook 的開機項目，也更耐得住斷電。沒有新的機型支援。

**已知問題：在部分電腦上，整台電腦可能突然凍結（v0.2.0 到 v0.3.7）。** 受影響的是使用簡易畫面驅動程式（`gbos_efifb`）的映像：`generic-x86`、`rog-ally`，以及 `amd-hx370` 的預設開機項目。`kano` 不使用它。畫面停住、滑鼠和鍵盤都沒有反應時，請按住電源鍵直到關機，再重新開機。還沒存檔的內容會不見，之前幾分鐘內才存的檔案也可能遺失或損壞。更新到 v0.3.8 之前請常存檔，重要的檔案另外留一份在別的地方。這是我們自己的驅動程式的錯誤。目前只在模擬的電腦上看過，還沒有在實體電腦上看過。v0.3.8 修好了，要重新建置映像並更新系統。[詳細說明](https://gitlab.com/aa22396584/googlebook-anywhere/-/blob/main/docs/TROUBLESHOOTING.md#在一般-pc-上整台電腦突然凍結)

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

**Known problem: on some computers the whole machine can suddenly freeze (v0.2.0 to v0.3.7).** Affected are images that use the simple screen driver (`gbos_efifb`): `generic-x86`, `rog-ally` and the default boot entry of `amd-hx370`. `kano` does not use it. When the picture stops and the mouse and keyboard no longer react, hold the power button until the computer is off, then start it again. Anything not saved yet is lost, and files saved in the last few minutes can be missing or damaged as well. Until you have updated to v0.3.8, save often and keep a copy of important files somewhere else. The fault is in our own driver. We have seen it only in an emulated PC, not on a real one so far. It is repaired in v0.3.8: build the image again and update the system. [Details](https://gitlab.com/aa22396584/googlebook-anywhere/-/blob/main/docs/TROUBLESHOOTING.en.md#on-a-regular-pc-the-whole-computer-suddenly-freezes)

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

# Googlebook Anywhere v0.3.6

## 中文

**這一版的更新程式會刪掉不屬於 Googlebook 的開機項目，事先不會提醒你。** v0.2.0 到 v0.3.6 都是這樣，v0.3.7 修好了，見[你自己加的開機項目](UPGRADE.md#你自己加的開機項目)。

這一版修好自行建置映像的流程，並讓保留資料的更新更耐得住斷電。沒有新的機型支援，也沒有新功能。

**自行建置映像恢復正常。** 先前的版本裡，`install/docker-install.sh`（macOS、Docker Desktop），以及沒有開發工具的 Linux 上的 `install/install.sh`，會在中途停止：缺少編譯器與工具，畫面上卻沒有列出來。現在 `install.sh` 會在下載 7.7 GB 之前列出所有缺少的套件，`install/install.sh --check-host` 只做這項檢查。另外修好一個偶發錯誤：`install.sh` 有時會誤報工作目錄是用其他設定或原始碼建的，或在建置 vendor 時誤拒。它不會產生錯誤的映像，通常重跑一次就會過。

**更新途中斷電。** 保留資料的更新現在每一步都先確實寫進磁碟，才做下一步。先前的版本到最後才把開機分割區的變更確實寫入，斷電時可能留下後面的變更、卻遺失前面的，開機選單因此可能指向不完整的版本。

**已經安裝的人：** 系統開得起來就不用做任何事。會遇到這個問題的，只有用 v0.2.0 到 v0.3.5 做保留資料的更新（`install/update.sh`、`write-usb.sh --keep-data`、安裝碟的「Update Googlebook on the internal disk」），而且更新途中斷電或拔線的情況。如果那之後系統開不起來，用這一版再跑一次同一個更新；若被拒絕，請開 issue。全新安裝不受影響。

**仍有的限制：**

- **更新如果中途停下，先把同一個更新重跑到完成，再安裝別的版本。** 手邊沒有那一版時，用比它新的版本，不要用較舊的。v0.3.6 以前（含）的更新程式，在更新中斷之後不一定會擋下較舊的 Google 組建。新系統可能已經升級過你的資料，換回舊系統後可能無法啟動。
- 斷電若剛好打斷開機分割區的寫入，它自己的目錄表（FAT）或更新的進度檔（`/gbos/update-state.txt`）可能只寫了一半。這時即使系統還開得起來，再跑一次更新也可能停住不動或被拒絕，例如顯示進度檔「is damaged」。遇到時請保留 `~/gbos-work/keys/`、不要再改動磁碟，並開 issue；另一條路是全新安裝，但會清掉 `/data`。
- 安裝碟自己的開機分割區沒有同樣的測試。它若損壞，重寫安裝碟即可，內建碟不受影響。
- 開機分割區只放得下一個版本時，更新中途有一段時間兩個版本都開不起來，這點和以前一樣。被舊版工具中斷過的磁碟，若再次更新時又斷電，也可能如此。兩種情況都再跑一次同一個更新就會寫完，`/data` 不受影響。

**測試狀態：** 更新程式在小型合成磁碟上，於每一次寫入磁碟之前模擬斷電，再從那個狀態把更新跑完。映像是在容器裡從零建置的，環境是用模擬方式執行 x86 的 ARM 主機。沒有測試：QEMU 開機自我測試（那台主機沒有 KVM）、真正的 x86 電腦、真實磁碟上的真實斷電，以及 KANO 實機。

## English

**The updater of this release deletes boot entries that do not belong to Googlebook, without warning you.** This is so in v0.2.0 to v0.3.6 and repaired in v0.3.7; see [Boot entries you added yourself](UPGRADE.en.md#boot-entries-you-added-yourself).

This release repairs building your own image and makes updates that keep your data more robust against a power cut. It adds no new models and no new features.

**Building your own image works again.** In earlier versions `install/docker-install.sh` (macOS, Docker Desktop), and `install/install.sh` on a Linux without developer tools, stopped partway: compilers and tools were missing, and nothing on the screen named them. `install.sh` now names every missing package before it downloads 7.7 GB, and `install/install.sh --check-host` does only that check. A random error is fixed as well: `install.sh` sometimes said that the work directory was made with other settings or sources, or refused while building the vendor partition. It never produced a wrong image, and running it again was usually enough.

**Power cuts during an update.** An update that keeps your data now makes sure that each step is on the disk before it takes the next one. Earlier versions flushed the changes of the boot partition only at the end, so a power cut could keep a later change and lose an earlier one, and the boot menu could then point at an incomplete version.

**If you already have it installed:** nothing has to be done when the system starts. Only an update that keeps data (`install/update.sh`, `write-usb.sh --keep-data`, or "Update Googlebook on the internal disk" on the installer stick), made with v0.2.0 to v0.3.5 and interrupted by a power cut or a pulled cable, could be affected. If the system has not started since then, run the same update once more with this version; if it is refused, open an issue. Fresh installations are not affected.

**Remaining limits:**

- **If an update stopped partway, run the same update again until it finishes, before you install any other release.** If you no longer have that release, use a newer one, never an older one. Up to v0.3.6 the updater does not always refuse an older Google build after an interrupted update. The newer system may already have upgraded your data, and the older one may then not start with it.
- A power cut in the middle of a write to the boot partition can leave its own tables (FAT) or the update's progress file (`/gbos/update-state.txt`) half written. Another run of the update may then hang or be refused, for example because the file "is damaged", even when the system still starts. In that case keep `~/gbos-work/keys/`, leave the disk as it is, and open an issue. A fresh installation is the other way out, but it erases `/data`.
- The installer stick's own boot partition has no such test. If it is damaged, write the stick again; the internal disk is not affected.
- When the boot partition holds only one version, neither version starts for a while during the update, as before. The same can happen on a disk that an older version left interrupted, if the power goes again during the next update. In both cases, running the same update once more completes it, and `/data` is not affected.

**Test status:** the updater was tested on small synthetic disks, with a simulated power cut before every flush to the disk and the update then finished from that state. The image was built from nothing in the container, on an ARM host that emulates x86. Not tested: the QEMU boot self-test (that host has no KVM), a native x86 computer, a real power cut on a real disk, and KANO hardware.

# Googlebook Anywhere v0.3.5


## 中文

這一版處理 ASUS CX34（brya／mithrax）內建麥克風，並更新 KANO 內建 SSD 的實測紀錄。

CX34 內建麥克風：`GBOS_CX34_AUDIO=1` 的建置現在有兩項設定。DRAS 的 `CaptureChannelMap` 改寫成 DRAS 讀得懂的 `<FL>2</FL><FR>3</FR>` 元素（Spin 714 維持 `<FL>0</FL><FR>1</FR>`）。核心命令列另外加上 `snd_sof_intel_hda_generic.dmic_num=4`，因為 MrChromebox 韌體的 ACPI 沒有 NHLT 表，SOF 無法自行得知 DMIC 數量。這項參數來自 [issue #15](https://gitlab.com/aa22396584/googlebook-anywhere/-/issues/15) 測試者的回報。旗標未設定或為 `0` 時，所有機型的開機命令列與先前逐字相同，Spin 714 不受影響。

為了讓 serial-debug 項目留在 1909 bytes 的命令列上限內，`GBOS_CX34_AUDIO=1` 時預設的 serial-debug 項目會拿掉 `loglevel=8` 與 `ignore_loglevel`（`GBOS_EC=drain` 則拿掉 `trace_instance=boot_mapped^traceoff@trace`）。

測試狀態：這兩項變更只在 CI 與隔離環境測試過，包含逐字比對預設命令列與各種 `GBOS_EC` 組合的長度。維護者沒有在 CX34 實機驗證。目前只有 issue #15 的測試者回報，用這組設定內建麥克風可以錄音。

KANO 文件：新增 2026-12-02 至 12-03 的內建 SSD 實測紀錄，包含保留資料更新、內建 A 槽開機、相機與麥克風錄製，以及 Android 休眠後再拍。色彩調整、連續物體橫移與模式切換的重複測試仍未完成。

## English

This release covers the built-in microphone on the ASUS CX34 (brya, mithrax) and updates the KANO internal-SSD record.

CX34 built-in microphone: a build with `GBOS_CX34_AUDIO=1` now carries two settings. The DRAS `CaptureChannelMap` is written as the `<FL>2</FL><FR>3</FR>` elements that DRAS can read (the Spin 714 keeps `<FL>0</FL><FR>1</FR>`). The kernel command line also gains `snd_sof_intel_hda_generic.dmic_num=4`, because the MrChromebox firmware ACPI has no NHLT table and SOF cannot see how many digital microphones are fitted. That parameter comes from the tester's report in [issue #15](https://gitlab.com/aa22396584/googlebook-anywhere/-/issues/15). With the flag unset or `0`, the boot command line of every profile is byte-identical to the previous release, so the Spin 714 is unaffected.

To keep the serial-debug entry within the 1909-byte command-line limit, the default serial-debug entry drops `loglevel=8` and `ignore_loglevel` when `GBOS_CX34_AUDIO=1` is set (`GBOS_EC=drain` drops `trace_instance=boot_mapped^traceoff@trace` instead).

Test status: both changes were tested in CI and in isolated tests, including byte-for-byte comparison of the default command lines and their lengths across the `GBOS_EC` combinations. The maintainers have not verified them on CX34 hardware. So far only the issue #15 tester has reported that the built-in microphone records with this configuration.

KANO documentation: adds the 2026-12-02 to 12-03 internal-SSD record, covering the keep-data update, boot from internal slot A, camera and microphone recording, and a photo after Android sleep. Color tuning, continuous object motion and repeated mode-switch tests remain open.

# Googlebook Anywhere v0.3.4


## 中文

修正用 `umask 077` 製作維護 USB 時，服務帳號無法進入 `/usr/bin` 的問題。受影響的 USB 可以開到 Linux 登入畫面，但 D-Bus 啟動失敗，NetworkManager 隨後停止，SSH 無法從網路連入。使用這一版的製碟工具重新建立受影響的 USB 即可套用修正。

製碟工具會保存來源目錄的權限。測試從實際產生的 ext4 檔案系統讀回一般目錄、私有 Wi-Fi 設定目錄與暫存目錄的權限。在 QEMU 中，修正版從乾淨的維護根目錄開機後自行取得 DHCP 位址，並通過已登記主機金鑰的 SSH 登入測試。保留資料安裝情境通過 55 項檢查。

專案首頁現在預設顯示英文，頁首可切換到完整繁體中文手冊。舊版英文網址仍可使用。新建立的原始碼封存隨附兩份手冊，重建舊標籤時沿用該版原有的檔案清單。

## English

Fixes maintenance USBs built under `umask 077`. On an affected USB, Linux reached its login prompt, but the D-Bus service account could not traverse `/usr/bin`. NetworkManager then stopped and SSH was unreachable. Rebuild an affected USB with the installer tools from this release to apply the fix.

The installer now preserves source directory permissions. The regression test reads back the modes of public system directories, private Wi-Fi configuration and temporary storage from the generated ext4 filesystem. A clean QEMU maintenance boot acquired a DHCP address and accepted an SSH login with the registered host key. The keep-data installer scenario passed all 55 checks.

The project homepage now opens in English and links to the complete Traditional Chinese guide. Existing English bookmarks still work. New source archives include both manuals, and rebuilding an older tag retains its original file list.

# Googlebook Anywhere v0.3.3


## 中文

這版修正 Acer Chromebook Spin 714 KANO 的內建相機與麥克風。啟用 0023 相機 overlay 的 KANO 測試 USB 已能預覽實景、拍照、重開照片、錄影，並在睡醒後再拍。

- 修正 NV12 列距與 Android 圖形緩衝區不一致造成的影像錯位，涵蓋預覽和 JPEG 共用緩衝區、多描述元平面與錄影輸出。1924×1092 實機色條照片的上下邊界偏移從 531 像素降至 0。
- 原生 Camera 錄得約 35 秒的 1080p H.264 實景影片，1049 幀全部可解碼。外部螢幕的亮暗變化已錄得，實物連續橫移仍待補驗。一次模式切換出現逾時，後續拍攝及錄影成功。
- 修正內建麥克風的 FL、FR 聲道對應，AAudio 在 48 kHz 的兩個聲道均收到訊號。

### 維護安裝碟

修正 ext4 工具處理剛好 60 bytes 的符號連結目標。先前建立實際維護根目錄時，這類連結會在檔案系統檢查失敗。新增的邊界測試會建立真正的 ext4 映像，核對 59、60、61 bytes 三種連結內容並執行 `e2fsck -fn`。

KANO 建置時可用 `GBOS_CAMERA_OVERLAY` 選用內建相機。發行封存提供來源、建置及安裝工具。詳見 [0023 驗收紀錄](VERIFICATION-v0.3.3.md) 和[版本歷史](RELEASE-HISTORY.md)。

## English

This release fixes the built-in camera and microphone on the Acer Chromebook Spin 714 KANO. A KANO test USB with the 0023 camera overlay enabled can preview a live scene, take a photo, reopen the photo, record video, and take another photo after waking from sleep.

- Fixes image misalignment caused by an NV12 stride that did not match the Android graphic buffer, covering the shared preview and JPEG buffer, multi-descriptor planes, and video output. On a 1924×1092 color-bar photo taken on hardware, the vertical edge offset dropped from 531 pixels to 0.
- The stock Camera app recorded about 35 seconds of 1080p H.264 live video; all 1049 frames decoded. Brightness changes on an external display were captured; continuous panning of a physical object still needs a follow-up check. One mode switch timed out; later stills and video recording succeeded.
- Fixes the FL and FR channel mapping of the built-in microphone. Both AAudio channels at 48 kHz received a signal.

### Maintenance installer stick

Fixes the ext4 tools' handling of symlink targets that are exactly 60 bytes. When a real maintenance root was created, those links failed the filesystem check. The new boundary tests build a real ext4 image, check 59-, 60-, and 61-byte link contents, and run `e2fsck -fn`.

KANO builds can opt into the built-in camera with `GBOS_CAMERA_OVERLAY`. The release archive provides the source, build, and install tools. See the [0023 verification record](VERIFICATION-v0.3.3.md) and the [release history](RELEASE-HISTORY.md).

# Googlebook Anywhere v0.3.2

## 中文

v0.3.2 讓 KANO 預設開啟 USB-C（typec），補上 CX34 內建音效所需的 SOF 拓樸與選用 DRAS 設定，加入相機 0016 metadata 診斷，並納入 ROG Ally 診斷 profile 與共用維護媒體的後續開發。各項實機範圍不同；CX34 音效與 0016 相機尚未在對應硬體完成驗收。v0.3.1 與更早的內容見 [完整版本紀錄](RELEASE-HISTORY.md)。

### KANO 預設開啟 USB-C（typec）

- KANO 建置沒有設定 `GBOS_EC` 時等於 `GBOS_EC=typec`：放行 `cros_ec`、`cros_ec_lpcs`、`cros_ec_dev`、`cros_ec_typec`、`cros_usbpd_notify`，讓 USB-C 做 USB3 與 DisplayPort alt mode。`sensors`、`buttons`、`drain` 仍須明確選用，而且 `drain` 不能和其他功能並用。其他機型維持不放行；對它們設 `typec` 仍會拒絕。
- 關掉：`GBOS_EC=none`，或把 `GBOS_EC` 設成空字串。`thunderbolt`、`cros_typec_switch`、`cros_ec_ucsi`、`cros_usbpd_charger` 維持封鎖。
- 載入 EC transport 之後，休眠失敗的復原仍可能重設 AP 並丟失進行中的寫入。硬體 S0ix 尚未量到。這是維護者接受的安全模型變更，不是新的實機驗收。
- USB-C 外接畫面與底座能用，是 issue #12 的使用者回報（零售 CP714-2W、v0.3.0、stock 韌體加 MrChromebox RW_LEGACY）。維護者尚未在實機確認。已發布的 v0.3.0 與 v0.3.1 映像仍是當時的預設（EC 封鎖）。
- 套用 typec 之後，serial-debug 命令列是 1892 bytes、quiet 是 1800 bytes，都在 builder 的 1909 bytes 限制內。drain 的 serial-debug 仍是 1909 bytes。

### CX34（brya／mithrax）內建音效

- 預設 KANO 映像多帶 sof-bin v2025.12.2 的 `sof-adl-max98360a-rt5682.tplg` 與 `sof-adl-max98357a-rt5682.tplg`。ADL 的 `RTL5682` + `MX98360A` 在註冊聲卡前會要第一份；擴大機若是 `MX98357A` 則要第二份。Spin 714 仍只點名原來的 max98373 + nau8825 拓樸。
- 同一發布再加兩份普通 `[[firmware]]` runtime 釘選：`sof-adl-max98360a-rt5682-2way.tplg` 與 `sof-adl-max98357a-rt5682-2way.tplg`。Linux v6.18 `sound/soc/sof/sof-pci-dev.c` 的 `sof_tplg_table` 在 `DMI_PRODUCT_FAMILY=Google_Brya` 且 OEM 字串是 `AUDIO_AMP-MAX98360_ALC5682VS_I2S_2WAY` 時改要 60a-2way；`AUDIO-AUDIO_MAX98357_ALC5682I_I2S_2WAY` 則要 57a-2way。沒有 cmdline `tplg_filename`。原來的非 2way 兩份仍在。
- DRAS 不會依聲卡名稱選 `hal_configs/audio_<key>.xml`。預設 `audio_default.xml` 仍是 `sof-nau8825`。`GBOS_CX34_AUDIO=1` 才改成 `sof-rt5682`（`hw:sofrt5682` 的喇叭、耳機、耳機麥、內建麥、HDMI）。這個選項會換掉 Spin 714 的音效設定。v0.3.2 的 CX34 內建麥 `CaptureChannelMap` 是文字 `-1 -1 0 1 -1 -1 -1 -1 -1 -1 -1`。DRAS 不解析這段文字，空對照會錄到靜音；後續原始碼改成 `<FL>2</FL><FR>3</FR>`。Spin 714 的 nau8825 對照不變。
- 有 `--adb-pubkey` 時，`kano-adb.sh` 在 `settings put` 重試一次後仍回 124，會改跑 `settings get`。get 印出 `1` 才當作這個設定已寫入，包含 get 自己回 124 但印出 `1`。確認是 `1` 才設定 `service.adb.listen_addrs=tcp:5555`。值不是 `1`，或 get 沒有可用的輸出，就照舊以非 0 結束，不開網路 adb。沒有 `--adb-pubkey` 的預設建置不包含這支腳本。
- 後續原始碼在 `GBOS_CX34_AUDIO=1` 的 quiet 與 serial-debug 命令列加上 `snd_sof_intel_hda_generic.dmic_num=4`（MrChromebox ACPI 沒有 NHLT，SOF 無法得知 DMIC 數量；libmodprobe 從核心命令列套用）。預設 typec 的 serial-debug 為了留在 1909 bytes 上限內，拿掉 `ignore_loglevel` 與 `loglevel=8`（1902 bytes）；quiet 是 1837 bytes。旗標未設定或 `0` 時與原本的 KANO 命令列逐字相同。這不是上面那次發布的內容。維護者尚未在 CX34 實機確認，只有 #15 測試者回報過。
- 狀態：`-2way` 拓樸是 implemented, not verified on CX34 with the -2way file。內建麥對照、`GBOS_CX34_AUDIO=1` 的 DRAS 與 `dmic_num=4` 是 implemented, not verified on CX34 hardware。檢查清單見 [排錯](TROUBLESHOOTING.md)。

### 相機

- KANO 的 `camera.libcamera` 仍是預設關閉的實驗選項。
- 0015 測試已到桌面並核對 USB 開機身分；列出一台相機但預覽黑屏，快門嘗試後未查到新圖片，同次 crash buffer 顯示 metadata 驗證中止。睡醒後 boot ID 與 slot 不變，相機仍黑屏。
- 0016 新增 metadata 診斷修補。HAL 已編譯，Android 17 catalog 的 348 個標準 tag 與出貨目標相符；簽署映像與保留資料版已完成離線驗證。實際出錯的 tag 尚未確認，映像尚未寫入實體碟，也尚未在 KANO 上做實機拍攝驗收。詳見 [KANO 狀態](STATUS-KANO.md)。

### 說明文件

- 排錯文件補上 v0.2.3 的 adb 首次設定繞過法（issue #6）。這是回報者在 CX34 上驗證，不是維護者實機複驗。
- 文件把 issue #3、#6、#8、#13 的機型寫成 ASUS Chromebook Vibe CX34 Flip（CX3401，1920x1200）。#3 的機型仍只是較可能，不是已確認。
- 相容表收錄零售 CP714-2W-5682 的使用者回報（HDMI 可用；v0.3.0 上 USB-C 外接畫面需 `GBOS_EC=typec`）。維護者尚未在該機確認。

### ROG Ally 診斷 profile

- 新增 ROG Ally RC71L 的 `probe-only` 診斷 profile（GOP + SwiftShader）。候選映像通過 QEMU／映像檢查與獨立讀回；實機開機、手把、Wi-Fi 與記憶卡皆未驗收。近期候選在 vendor AVB 封裝失敗，沒有已驗收的實機映像。詳見 [新機型](NEW-DEVICE.md)。

### 共用維護媒體

- 共用診斷映像與唯讀選單有後續開發，控制器可綁定可選的 `rog-ally` 來源。診斷選單仍只做唯讀預覽，沒有呼叫寫入控制器。安裝、更新與復原仍未接入維護啟動流程；KANO、HX370、ROG Ally 也尚未用同一支 USB 完成實機驗證。詳見 [共用安裝器](UNIVERSAL-INSTALLER.md)。

### 發行與驗證範圍

- 發行產物是安裝／建置腳本封存包與 SHA-256；不提供 Google 系統映像、韌體或簽章私鑰。
- 實驗室候選映像的離線或 QEMU 檢查不是完整 Android 開機或硬體驗收。

## English

v0.3.2 turns USB-C (typec) on by default for KANO, adds the SOF topologies and optional DRAS settings that CX34 built-in audio needs, includes camera 0016 metadata diagnostics, and takes in later work on the ROG Ally diagnostic profile and shared maintenance media. Hardware coverage differs by item; CX34 audio and the 0016 camera have not completed acceptance on the corresponding hardware. For v0.3.1 and earlier, see the [full release history](RELEASE-HISTORY.md).

### USB-C (typec) on by default for KANO

- When a KANO build does not set `GBOS_EC`, that is the same as `GBOS_EC=typec`: it allows `cros_ec`, `cros_ec_lpcs`, `cros_ec_dev`, `cros_ec_typec`, and `cros_usbpd_notify`, so USB-C can do USB3 and DisplayPort alt mode. `sensors`, `buttons`, and `drain` still have to be selected explicitly, and `drain` cannot be combined with the other functions. Other models stay disallowed; setting `typec` for them is still rejected.
- To turn it off: `GBOS_EC=none`, or set `GBOS_EC` to an empty string. `thunderbolt`, `cros_typec_switch`, `cros_ec_ucsi`, and `cros_usbpd_charger` stay blocked.
- After the EC transport is loaded, recovery from a failed suspend can still reset the AP and lose in-progress writes. Hardware S0ix has not been measured. This is a safety-model change the maintainer accepted, not new hardware acceptance.
- That USB-C external display and a dock work is a user report on issue #12 (retail CP714-2W, v0.3.0, stock firmware plus MrChromebox RW_LEGACY). The maintainer has not confirmed it on hardware. Published v0.3.0 and v0.3.1 images still use the defaults of their day (EC blocked).
- After typec is applied, the serial-debug command line is 1892 bytes and quiet is 1800 bytes, both within the builder's 1909-byte limit. drain's serial-debug remains 1909 bytes.

### Built-in audio on CX34 (brya/mithrax)

- The default KANO image now also carries `sof-adl-max98360a-rt5682.tplg` and `sof-adl-max98357a-rt5682.tplg` from sof-bin v2025.12.2. Before registering the sound card, ADL `RTL5682` + `MX98360A` asks for the first; if the amplifier is `MX98357A`, it asks for the second. Spin 714 still names only the original max98373 + nau8825 topology.
- The same release also adds two ordinary `[[firmware]]` runtime pins: `sof-adl-max98360a-rt5682-2way.tplg` and `sof-adl-max98357a-rt5682-2way.tplg`. Linux v6.18 `sound/soc/sof/sof-pci-dev.c`'s `sof_tplg_table` asks for 60a-2way when `DMI_PRODUCT_FAMILY=Google_Brya` and the OEM string is `AUDIO_AMP-MAX98360_ALC5682VS_I2S_2WAY`; it asks for 57a-2way when the string is `AUDIO-AUDIO_MAX98357_ALC5682I_I2S_2WAY`. There is no cmdline `tplg_filename`. The original two non-2way files remain.
- DRAS does not choose `hal_configs/audio_<key>.xml` from the sound card name. The default `audio_default.xml` is still `sof-nau8825`. Only `GBOS_CX34_AUDIO=1` switches it to `sof-rt5682` (speaker, headset, headset mic, built-in mic, and HDMI of `hw:sofrt5682`). This option replaces the Spin 714 audio settings. v0.3.2 wrote the CX34 built-in mic `CaptureChannelMap` as the text `-1 -1 0 1 -1 -1 -1 -1 -1 -1 -1`. DRAS does not parse that text, so the empty map records silence; later source writes `<FL>2</FL><FR>3</FR>`. The nau8825 mapping on Spin 714 is unchanged.
- When `--adb-pubkey` is set, if `kano-adb.sh` still returns 124 after one `settings put` retry, it falls back to `settings get`. Only if get prints `1` is the setting treated as written, including the case where get itself returns 124 but prints `1`. Only after confirming `1` does it set `service.adb.listen_addrs=tcp:5555`. If the value is not `1`, or get has no usable output, it still exits non-zero as before and does not enable network adb. Default builds without `--adb-pubkey` do not include this script.
- Later source appends `snd_sof_intel_hda_generic.dmic_num=4` to the quiet and serial-debug command lines when `GBOS_CX34_AUDIO=1` (MrChromebox ACPI has no NHLT table, so SOF cannot see the DMIC count; libmodprobe applies it from the kernel command line). Default typec serial-debug drops `ignore_loglevel` and `loglevel=8` to stay within the 1909-byte limit (1902 bytes); quiet is 1837 bytes. Unset or `0` stays byte-identical to the previous KANO command line. This was not part of the release described above. Maintainers have not verified it on CX34 hardware; only the #15 tester reported it.
- Status: the `-2way` topologies are implemented, not verified on CX34 with the -2way file. The built-in mic mapping, the `GBOS_CX34_AUDIO=1` DRAS change, and `dmic_num=4` are implemented, not verified on CX34 hardware. For the checklist, see [Troubleshooting](TROUBLESHOOTING.en.md).

### Camera

- KANO's `camera.libcamera` is still an experimental option, off by default.
- The 0015 test reached the desktop and checked the USB boot identity; one camera was listed but the preview was black, no new picture was found after a shutter attempt, and the crash buffer from that run showed metadata validation aborting. After wake, the boot ID and slot were unchanged, and the camera was still a black screen.
- 0016 adds a metadata diagnostic patch. The HAL has been compiled; the 348 standard tags in the Android 17 catalog match the shipping target; the signed image and the keep-data variant completed offline verification. The tag that actually fails has not been identified, the image has not been written to a physical disk, and camera acceptance on KANO hardware has not been done. See [KANO status](STATUS-KANO.md).

### Documentation

- The troubleshooting doc adds the v0.2.3 first-setup adb bypass (issue #6). This was verified by the reporter on a CX34, not re-checked on hardware by the maintainer.
- The docs record the model for issues #3, #6, #8, and #13 as the ASUS Chromebook Vibe CX34 Flip (CX3401, 1920x1200). The model for #3 is still only the more likely one, not confirmed.
- The compatibility table includes a user report for retail CP714-2W-5682 (HDMI works; on v0.3.0, USB-C external display needs `GBOS_EC=typec`). The maintainer has not confirmed that machine.

### ROG Ally diagnostic profile

- Adds a `probe-only` diagnostic profile for the ROG Ally RC71L (GOP + SwiftShader). Candidate images passed QEMU/image checks and an independent read-back; boot, gamepad, Wi-Fi, and the memory card on hardware have not been accepted. A recent candidate failed vendor AVB packaging; there is no accepted hardware image. See [New devices](NEW-DEVICE.md).

### Shared maintenance media

- Later work on the shared diagnostic image and the read-only menu; the controller can bind an optional `rog-ally` source. The diagnostic menu is still read-only preview and does not call the write controller. Install, update, and recovery are still not wired into the maintenance boot flow; KANO, HX370, and ROG Ally have also not completed hardware verification with the same USB stick. See [Universal installer](UNIVERSAL-INSTALLER.md).

### Release and verification scope

- The release artifact is the install/build script archive and its SHA-256; it does not provide Google system images, firmware, or signing private keys.
- Offline or QEMU checks of lab candidate images are not full Android boot or hardware acceptance.

# Googlebook Anywhere v0.3.1

## 中文

這版整理 KANO 的 USB 容量與機型識別、首次設定、背光及相機實驗功能，並推進共用維護媒體與更新防護。各功能的實機範圍不同，詳見 [驗收紀錄](VERIFICATION-v0.3.1.md)；v0.3.0 與更早的內容見 [完整版本紀錄](RELEASE-HISTORY.md)。

### KANO 首次使用與背光

- R6 測試 USB 的 F2FS 資料區讀得 42,919,243,776 bytes，型號顯示 Acer Chromebook Spin 714；一次正常關機再開機後容量與型號仍相符。資料與設定完整保留、冷開機連線穩定性仍待驗證。
- R6 首次設定未輸入 PIN，選擇 Skip、再選 Skip anyway 後抵達桌面；一般 Not now 路徑仍有問題。略過 PIN 的建置選項預設關閉，不能推論所有首次設定路徑都已修好。
- KANO 預設鍵盤背光曲線已調整，以處理先前最後一級亮度跳升；調整後尚未實機驗證。新的鍵盤模組為選用、預設關閉；曲線與模組是不同的變更。反覆睡醒、闔蓋與冷開機的背光表現仍待實測。

### 相機

- KANO 的 `camera.libcamera` 仍是預設關閉的實驗選項。來源候選 0006–0009 包含 CPU NV12、JPEG 容量與 stride、原生 buffer 及縮圖 stride 防護。相關候選通過 Android NDK 編譯與新映像離線檢查；這不是相機拍攝驗收。
- 先前 R8 原生診斷顯示相機 total／normal 均為 0。新映像尚未寫入或開機，預覽、拍照與睡醒恢復均待實測；詳見 [KANO 狀態](STATUS-KANO.md)。

### 共用 USB 與更新

- 已加入機型辨識、資料清單檢查、共用維護媒體診斷與預覽等開發功能。共用介面目前不授權寫入；內部已有受限的安裝與更新後端，但尚未接入共用維護啟動流程，不能據此宣稱同一支 USB 已能替 KANO 與 HX370 安裝、更新或復原。
- 更新工具加強來源、目標與寫入階段的檢查，調整舊版更新器的檔案描述符與資料傳輸，並補充測試及 CI 整理。模擬與離線檢查不能代替實體裝置的保留資料更新、失敗回復及備份還原驗收；操作與限制見 [共用安裝器](UNIVERSAL-INSTALLER.md) 和 [更新說明](UPGRADE.md)。

### 發行與驗證範圍

- 發行產物為安裝／建置腳本封存包與 SHA-256，不包含 Google 系統映像、韌體或簽章私鑰。
- 實驗室候選映像完成離線檢查，並非完整 Android 開機或硬體驗收；KANO QEMU 無 GPU，完整 Android 開機及 `system_server` 檢查維持 NOT_RUN。
- 相機、聲音與輸入周邊、睡眠／S0ix／拔電耗電、備份還原、內建碟更新回退及雙機共用 USB 的完成標準見 [剩餘目標](KANO-REMAINING-GOALS.md)。

## English

This release tidies KANO USB capacity and model identification, first-time setup, keyboard backlight, and experimental camera work, and advances shared maintenance media and update safeguards. Hardware coverage differs by feature; see the [verification record](VERIFICATION-v0.3.1.md). For v0.3.0 and earlier, see the [full release history](RELEASE-HISTORY.md).

### KANO first use and backlight

- The F2FS data partition on the R6 test USB read 42,919,243,776 bytes, and the model shown was Acer Chromebook Spin 714; after one normal shutdown and reboot, the capacity and model still matched. Full retention of data and settings, and connection stability across a cold boot, still need verification.
- R6 first-time setup reached the desktop without entering a PIN, by choosing Skip and then Skip anyway; the ordinary Not now path still has problems. The build option that skips the PIN is off by default, and this does not mean every first-setup path is fixed.
- The default KANO keyboard backlight curve has been adjusted to address the previous jump at the last brightness step; the adjustment has not been verified on hardware. The new keyboard module is optional and off by default; the curve and the module are separate changes. Backlight behaviour across repeated sleep/wake, lid close, and cold boot still needs measurement on hardware.

### Camera

- KANO's `camera.libcamera` is still an experimental option, off by default. Source candidates 0006–0009 include CPU NV12, JPEG capacity and stride, native buffer, and thumbnail stride guards. Related candidates passed Android NDK compilation and offline checks of a new image; that is not camera capture acceptance.
- Earlier R8 native diagnostics showed camera total/normal both at 0. The new image has not been written or booted; preview, capture, and recovery after wake still need measurement on hardware. See [KANO status](STATUS-KANO.md).

### Shared USB and updates

- Development work was added for model identification, data-inventory checks, and shared maintenance-media diagnostics and preview. The shared interface does not currently authorize writes; a limited install and update backend already exists internally, but it is not wired into the shared maintenance boot flow, so this does not mean the same USB stick can already install, update, or recover both KANO and HX370.
- The update tools tighten checks at the source, target, and write stages, adjust file descriptors and data transfer in the older updater, and add tests and CI cleanup. Simulation and offline checks are not a substitute for keep-data update, failure recovery, and backup-restore acceptance on physical devices. For the procedure and limits, see [Universal installer](UNIVERSAL-INSTALLER.md) and [Upgrade notes](UPGRADE.md).

### Release and verification scope

- The release artifact is the install/build script archive and its SHA-256; it does not include Google system images, firmware, or signing private keys.
- Lab candidate images completed offline checks; that is not full Android boot or hardware acceptance. KANO QEMU has no GPU, so full Android boot and `system_server` checks remain NOT_RUN.
- Completion criteria for camera, audio and input peripherals, sleep/S0ix/unplugged power use, backup and restore, keep-data update rollback on the internal disk, and a shared USB stick for two machines are in [Remaining goals](KANO-REMAINING-GOALS.md).

# Googlebook Anywhere v0.3.0

## 中文

v0.3.0 接上 AVX-IFMA 建置期修補、選用的機型顯示密度（issue #5）、唯讀的新版本提示（issue #7）、停用 Google 系統更新（issue #6），並加入 lapis 16658739 的釘選與實驗性 KANO EC drain。v0.2.3 與更早的內容見 [完整版本紀錄](RELEASE-HISTORY.md)。

### 顯示大小

- 新的選用機型設定 `[display] density`（120–480）：寫入 vendor `build.prop` 的 `ro.sf.lcd_density`，讓顯示大小可以調得更小（issue #5）。沒設定時保留既有的顯示密度；內建機型都不改變預設的顯示設定。

### 新版本提示

- 新增 `install/check-updates.py`（唯讀）：檢查 Google 有沒有比選定的 `GBOS_LAPIS_BUILD`（預設 16452207）更新的 lapis build，以及這個專案有沒有更新的 release（issue #7）。`update.sh` 與 `install.sh` 只在有新版本時印一行提示，不會讓安裝或更新失敗；`--no-update-check` 或 `GBOS_NO_UPDATE_CHECK=1` 關閉。見 `docs/UPGRADE.md`「怎麼知道有新版本」。

### CPU 需求

- 17 個 host ELF 含經 manifest 精確核對的 Rust `zmij` 浮點格式化 IFMA pattern；三個內建機型設定（kano、amd-hx370、generic-x86）都預設啟用 `patch_ifma`，啟用時會在建置期精確修補。CPU 限制、殘留指令與掃描邊界見 `docs/COMPATIBILITY.md`；Android 17 keep-data 更新的未驗證項目與金鑰備份要求見 `docs/UPGRADE.md`。

### 建置期 IFMA 檢查與修補

- 建置期 IFMA 檢查：修補 17 個已知目標 ELF，並以 fail-closed scanner 檢查整個分割區（全部 x86 ELF 與巢狀容器），任何未釘選的命中都會停止建置。
- 現代 zstd／lz4 frame（不含 legacy LZ4）只要解碼失敗，一律停止建置，不能用 pin 放行；主機上沒有或無法啟動 `zstd`／`lz4` 解碼器時同樣停止建置；legacy LZ4 失敗時若已寫出位元組，也一律停止建置。
- 可 pin 白名單（v0.3.0）：`unsupported_allowlist` 的精確 pin 只能放行完全沒有解出任何位元組的內容：以 magic 辨識的未知或不支援映像（例如 AVB0 vbmeta）、超過巢狀深度、缺少 erofs／sparse／ext4 工具或被該工具拒絕且沒有寫出任何輸出的映像、前導 NUL 之後、其餘全是 NUL 的 0 輸出 gzip／xz frame、依 0 輸出規則的 legacy LZ4、central directory 無法解析的 ZIP，以及 payload 從未解碼的 bzImage（沒有 HdrS、payload 起點在檔外，或 payload 範圍超出檔尾而檔內剩餘位元組解不出任何內容（解得出就先掃描再以不能 pin 的錯誤停止）、payload magic 認不得；另有主機上沒有對應 zstd／LZ4 frame 解碼器的情況）。永遠不能 pin 的格式（LZO、legacy LZ4）優先於「payload 範圍超出檔尾且解不出任何內容」這條：這兩種格式即使超出檔尾而解不出內容，也停止建置、不能 pin。legacy LZ4 的 bzImage payload 比照 Linux `unlz4()`（中段遇到 magic 繼續同一串流、0-size 區塊或剩不到 4 bytes 正常結束），任何失敗都先掃描已解出的部分再停止建置，永遠不能 pin；LZO kernel（`CONFIG_KERNEL_LZO`）以 `lzop -dc` 解碼後掃描，沒有或無法使用 `lzop` 時停止建置，不能 pin；bzImage 解碼器有逾時（30 秒加每 4 MiB 1 秒）與 512 MiB 輸出上限，超過時先掃描已產生的部分再停止建置。bzImage payload 只要解出過位元組，之後才在 checksum／CRC／尾端資料失敗，也一樣先掃描再以不能 pin 的錯誤停止建置；gzip 比照 kernel 的 `__gunzip`，CRC32／ISIZE 不符不算錯誤，照常解碼並掃描。內容只要曾被解出或部分解出（例如 bzImage 解出後尾端有多餘資料、`.ko.gz`／`.ko.xz`／`.ko.zst` 解出的不是 ELF、ZIP 有讀不出的成員），scanner 會先掃描已解出的位元組（IFMA 命中優先回報），再以不能 pin 的錯誤停止建置；其他非預期的例外一律轉成停止建置的錯誤，不會讓 scanner 崩潰。
- `install.sh` 會把 APEX 金鑰資訊記進 `build/params`，金鑰組改變時不會沿用快取的建置；`--update` 會把舊建置改名為 `build.prev` 再重建。

### APK／APEX ZIP 對齊

- 修正重簽 APK／APEX 的 ZIP padding；16658739 的 PackageManager 會拒絕未對齊的 APEX，先前候選因此在 KANO 上造成 `system_server` crash-loop。新增強制全分割區 APK／APEX 對齊 gate，對齊或掃描失敗即停止；新候選的交付紀錄為 291/291 通過。

### 停用 Google 的系統更新（update_engine）

- vendor 新增 `etc/init/gbos-no-ota.rc`（每個 profile 都有，不在某一機型的 hooks 裡）：在 `update_engine.rc` 啟用 `update_engine` 之後，init 用同一個觸發條件執行 `stop update_engine`；QEMU 開機中它從未啟動。Google 的 OTA 簽章仍會過，但推測這個映像做不完那次更新（增量來源區塊對不上、完整包換不了 slot），首次設定會在同一步重來；開機選單不會跟著 Google boot-control 的 slot 切換，而 Google OTA 和 `install/gbos-update.py` 會爭用 inactive slot。Play 商店更新 app 不經過 `update_engine`。KANO keep-data 更新後 uptime 65 分鐘時讀回 `update_engine` 為 stopped；尚未證明它全程不曾啟動，首次設定能否走完與 GMS 的反應也未驗證。

### lapis 16658739 與保留資料更新

- 新增 build 16658739（CL3B.260622.276.R4）與對應 Microdroid IFMA 容器的精確釘選；用 `GBOS_LAPIS_BUILD=16658739` 選用。預設仍是 16452207，不能把專案版本與 Google build 當成同一個版號。
- 更新到內建碟要使用安裝碟的「Update Googlebook on the internal disk (keep data)」，不要對內建碟使用 `write-usb.sh --keep-data`。沿用同一組 AVB 與 APEX 簽章身分，先備份；跨 Google build 開機後，舊版不一定能讀取升級過的 `/data`。步驟見 [更新說明](UPGRADE.md)。
- 2026-10-29 已在 KANO 由 16452207 slot a 保留資料更新至 16658739 slot b，完成開機且 30 分鐘以上沒有 `system_server` 重啟。逐使用者的套件清單、帳號數、設定、鎖定狀態與主要使用者的檔名比對相同；個人檔案內容、逐項 App 資料及登入有效性未驗證。成功更新後退回舊版也未驗證，不能把失敗候選的舊版開機當成這項證明。詳見 [v0.3.0 驗收紀錄](VERIFICATION-v0.3.0.md)。

### KANO 螢幕自行亮起與 EC drain

- 新增獨立選項 `GBOS_EC=drain`，不能和 `sensors`、`typec`、`buttons` 並用。它只解除 transport pair `cros_ec`、`cros_ec_lpcs` 的封鎖，並使用原本放行的 `cros_ec_proto`，消費 EC 的 MKBP 事件佇列，處理螢幕自行亮起的問題。預設仍封鎖 EC；KANO 在 timeout 入睡後約 33 分鐘沒有螢幕自行喚醒，之後鍵盤喚醒成功（`WAKE_KEY`）。S0ix、真實電源鍵、闔蓋／開蓋與音訊未驗證，33 分鐘以上的待機也未驗證。
- drain 仍封鎖 `cros_ec_dev` 等 consumers，以及 `cros_ec_hwmon`、`cros_ec_rpmsg`、`cros_ec_uart`、`cros_ec_wdt`、`gpio_cros_ec`、`rtc_cros_ec` 六個額外模組；安裝碟的命令列模板也涵蓋它們。
- 載入 transport 後，休眠失敗的復原可能重設 AP，造成資料遺失。QEMU 沒有 EC，不能證明事件排空、真實電源鍵或硬體 S0ix 正常；drain 仍是實驗選項。風險與先決條件見 [安全說明](SAFETY.md)。

### 模組檢查

- `check-ko.py` 核對 allocated 版本表與 `module_layout`，格式或版本不合就停止，避免把不相容的核心模組當成有效輸入。這是靜態檢查，不能代替實機載入證據。

### 發行與驗證範圍

- 發行產物是安裝／建置腳本封存包與 SHA-256；不提供 Google 系統映像、韌體或簽章私鑰。`tools/release/published-images.sha256` 只釘選公開文件截圖，不是磁碟映像清單。
- KANO QEMU 沒有 GPU；自我測試對完整 Android 開機驗收（`boot_completed`、`system_server` 重啟檢查）回報 NOT_RUN，不能據此宣稱完整開機成功；其餘自我測試照常把關（issue #17）。
- 軟體 gate 與實機證據分開記錄；結果與未驗證範圍見 [v0.3.0 驗收紀錄](VERIFICATION-v0.3.0.md)。

## English

v0.3.0 lands the AVX-IFMA build-time patches, optional per-model display density (issue #5), a read-only newer-version notice (issue #7), disabling Google system updates (issue #6), plus the lapis 16658739 pins and experimental KANO EC drain. For v0.2.3 and earlier, see the [full release history](RELEASE-HISTORY.md).

### Display size

- New optional per-model setting `[display] density` (120–480): writes `ro.sf.lcd_density` in vendor `build.prop`, so the display can be made smaller (issue #5). When it is unset, the existing density is kept; none of the built-in models change their default display settings.

### Newer-version notice

- Adds `install/check-updates.py` (read-only): checks whether Google has a lapis build newer than the selected `GBOS_LAPIS_BUILD` (default 16452207), and whether this project has a newer release (issue #7). `update.sh` and `install.sh` print one notice line only when something is newer, and do not fail the install or update; `--no-update-check` or `GBOS_NO_UPDATE_CHECK=1` turns it off. See `docs/UPGRADE.md`, "How to tell whether there is a new version".

### CPU requirements

- 17 host ELFs contain a Rust `zmij` floating-point formatting IFMA pattern that was checked exactly against the manifest; all three built-in model profiles (kano, amd-hx370, generic-x86) enable `patch_ifma` by default, and when it is enabled the pattern is patched exactly at build time. CPU limits, leftover instructions, and scan boundaries are in `docs/COMPATIBILITY.en.md`; unverified items for Android 17 keep-data updates and the key-backup requirement are in `docs/UPGRADE.md`.

### Build-time IFMA checks and patches

- Build-time IFMA checks: patch the 17 known target ELFs, and scan the whole partition with a fail-closed scanner (every x86 ELF and nested container); any hit that is not pinned stops the build.
- Modern zstd/lz4 frames (not legacy LZ4) always stop the build when decoding fails, and cannot be allowed through with a pin; the build also stops if `zstd`/`lz4` decoders are missing or cannot be started on the host; a legacy LZ4 failure also always stops the build if any bytes were already written.
- Pinnable allowlist (v0.3.0): an exact pin in `unsupported_allowlist` can only allow content from which no bytes were decoded at all: unknown or unsupported images identified by magic (for example AVB0 vbmeta), nesting depth exceeded, images missing erofs/sparse/ext4 tools or rejected by that tool with no output written, after a leading NUL, all-NUL 0-output gzip/xz frames, legacy LZ4 under the 0-output rule, ZIPs whose central directory cannot be parsed, and bzImages whose payload was never decoded (no HdrS, payload start past the end of the file, or payload range past the end of the file and the remaining bytes in the file decode to nothing (if they do decode, they are scanned first and the build then stops with an error that cannot be pinned), or unrecognized payload magic; also the case where the host has no matching zstd/LZ4 frame decoder). Formats that can never be pinned (LZO, legacy LZ4) take priority over the "payload range past the end of the file and nothing decodes" rule: even if those two formats go past the end of the file and decode nothing, the build stops and they cannot be pinned. A legacy LZ4 bzImage payload follows Linux `unlz4()` (if magic is seen mid-stream, continue the same stream; a 0-size block or fewer than 4 bytes left ends normally); any failure is scanned for what was already decoded, then the build stops, and it can never be pinned; an LZO kernel (`CONFIG_KERNEL_LZO`) is decoded with `lzop -dc` and then scanned; if `lzop` is missing or cannot be used, the build stops and it cannot be pinned; the bzImage decoder has a timeout (30 seconds plus 1 second per 4 MiB) and a 512 MiB output cap; if either is exceeded, what was already produced is scanned and the build then stops. If a bzImage payload has already decoded any bytes and only later fails a checksum/CRC/trailing-data check, the decoded part is scanned first and the build then stops with an error that cannot be pinned; gzip follows the kernel's `__gunzip`, and a CRC32/ISIZE mismatch is not treated as an error — decoding and scanning continue as usual. Whenever content has been decoded or partly decoded (for example a bzImage that decodes and then has trailing extra data, a `.ko.gz`/`.ko.xz`/`.ko.zst` that does not decode to an ELF, or a ZIP with unreadable members), the scanner first scans the bytes already decoded (IFMA hits are reported first) and then stops the build with an error that cannot be pinned; any other unexpected exception is turned into a build-stopping error and will not crash the scanner.
- `install.sh` records APEX key information in `build/params`, so a changed keyset will not reuse a cached build; `--update` renames the old build to `build.prev` and rebuilds.

### APK/APEX ZIP alignment

- Fixes ZIP padding when re-signing APK/APEX files; PackageManager on 16658739 rejects unaligned APEX, and earlier candidates therefore crash-looped `system_server` on KANO. Adds a mandatory whole-partition APK/APEX alignment gate; alignment or scan failure stops the build. The delivery record for the new candidate is 291/291 passed.

### Disable Google system updates (update_engine)

- Vendor adds `etc/init/gbos-no-ota.rc` (present in every profile, not in a per-model hook): after `update_engine.rc` enables `update_engine`, init runs `stop update_engine` on the same trigger; it never started during a QEMU boot. Google's OTA signature would still pass, but this image is not expected to finish that update (incremental source blocks would not match, and a full package would not switch the slot), so first-time setup would repeat at the same step; the boot menu does not follow Google boot-control slot switches, and a Google OTA and `install/gbos-update.py` would contend for the inactive slot. Play Store app updates do not go through `update_engine`. After a KANO keep-data update, a read-back at 65 minutes of uptime showed `update_engine` as stopped; that does not prove it never started for the whole time, and whether first-time setup can finish and how GMS reacts have not been verified.

### lapis 16658739 and keep-data updates

- Adds build 16658739 (CL3B.260622.276.R4) and exact pins for the matching Microdroid IFMA containers; select it with `GBOS_LAPIS_BUILD=16658739`. The default is still 16452207; do not treat the project version and the Google build as the same number.
- To update the internal disk, use "Update Googlebook on the internal disk (keep data)" on the installer stick; do not use `write-usb.sh --keep-data` on the internal disk. Keep the same AVB and APEX signing identity, and back up first; after booting across a Google build, the older version may not be able to read the upgraded `/data`. Steps are in [Upgrade notes](UPGRADE.md).
- On 2026-10-29, KANO was updated from 16452207 slot a to 16658739 slot b with data kept, completed boot, and had no `system_server` restart for more than 30 minutes. Per-user package lists, account counts, settings, lock state, and the primary user's file names compared equal; personal file contents, per-app data, and whether logins remained valid were not verified. Rolling back to the older version after a successful update was also not verified; a failed candidate booting the old version is not that proof. See the [v0.3.0 verification record](VERIFICATION-v0.3.0.md).

### KANO screen turning itself on, and EC drain

- Adds the independent option `GBOS_EC=drain`, which cannot be combined with `sensors`, `typec`, or `buttons`. It only unblocks the transport pair `cros_ec` and `cros_ec_lpcs`, and uses the already allowed `cros_ec_proto`, to consume the EC MKBP event queue and address the screen turning itself on. The default still blocks the EC; on KANO, after timeout sleep, the screen did not wake itself for about 33 minutes, and a later keyboard wake succeeded (`WAKE_KEY`). S0ix, the real power button, lid close/open, and audio have not been verified, and standby longer than 33 minutes has not been verified either.
- drain still blocks consumers such as `cros_ec_dev`, and six extra modules: `cros_ec_hwmon`, `cros_ec_rpmsg`, `cros_ec_uart`, `cros_ec_wdt`, `gpio_cros_ec`, and `rtc_cros_ec`; the installer-stick command-line templates cover them as well.
- After the transport is loaded, recovery from a failed suspend may reset the AP and lose data. QEMU has no EC, so it cannot prove event draining, the real power button, or hardware S0ix; drain remains an experimental option. Risks and prerequisites are in [Safety notes](SAFETY.md).

### Module checks

- `check-ko.py` checks the allocated version table and `module_layout`, and stops on a format or version mismatch, so an incompatible kernel module is not accepted as valid input. This is a static check, not a substitute for evidence of loading on hardware.

### Release and verification scope

- The release artifact is the install/build script archive and its SHA-256; it does not provide Google system images, firmware, or signing private keys. `tools/release/published-images.sha256` pins only public documentation screenshots, not a list of disk images.
- KANO QEMU has no GPU; the self-tests report NOT_RUN for full Android boot acceptance (`boot_completed`, `system_server` restart checks), so that must not be read as a successful full boot; the other self-tests still gate as usual (issue #17).
- Software gates and hardware evidence are recorded separately; results and unverified scope are in the [v0.3.0 verification record](VERIFICATION-v0.3.0.md).

# Googlebook Anywhere v0.2.3

## 中文

v0.2.3 改發行說明的版面，並補上建置時的韌體檢查與 stage 2 自我測試用的名字。v0.2.2 與更早的內容見完整版本紀錄。

### 發行說明的版面

- `docs/RELEASE-NOTES.md` 只放目前這一版。發版時把上一版整段原樣移到 `docs/RELEASE-HISTORY.md` 標題下方的最前面，只刪掉該段的狀態註解行。
- 打 tag 的 pipeline 把整個 `docs/RELEASE-NOTES.md` 原樣當成發行說明發布（不切段），再空一行補上指向同一個 tag 的 `docs/RELEASE-HISTORY.md` 絕對連結。

### 韌體檢查

- `builder/kmod/check-firmware.py` 的任何輸出都不得含本機建置路徑。韌體名稱、釘選的 `path`、模組標籤或命中的宣告若含建置根目錄文字，檢查以 `firmware name contains a local build path` 失敗，只以 repr 印遮罩後的名稱。`firmware-report.json` 的診斷欄位先把建置路徑 scrub 成邏輯名稱，資料欄位不做路徑改寫；所有 JSON 字串在最後 guard 時若仍含建置根目錄文字，整段換成 `diagnostic withheld: it contained a local build path`，而且這次執行失敗。沒有殘留建置根目錄文字的欄位照原樣寫出。`PINNED firmware:` 與 `ADVISORY firmware pin:` 若仍含建置根目錄文字，整次檢查失敗。
- 反向檢查把 profile 每一筆 `[[firmware]]` 釘選對上載入閉包內模組的 `firmware=` 宣告。v0.2.3 這個反向檢查是 advisory：對不上時建置 log 印 `ADVISORY firmware pin:`，並記入報告的 `advisories`，不改變退出碼。`requested_by` 與 `loaded_by` 的格式仍由 profile 驗證，格式錯誤仍是 profile 錯誤。
- `PASS` 證明正向檢查的必要韌體都在、必要模組的 metadata 檢查通過、沒有本機路徑外洩。它不證明每筆釘選都被某個實際會載入的模組請求，也不證明 advisory 為 0 的釘選在真機上一定被載入。目前 `kano`、`generic-x86` 與 `amd-hx370` 三個 profile 的必要模組都沒有宣告韌體，真正宣告韌體的驅動（`iwlwifi`、`btintel`、`xe`、`amdgpu`、SOF）都只記錄不攔截（report-only），所以 `PASS` 不代表這些韌體釘選已被這個檢查核對。

### stage 2 的 DROP 與未綁定名字

- `builder/image.py` 再次設定 `DROP = devprofile.first_stage_drop(PROF)`。QEMU 自我測試用它確認 first stage 沒有載入 `cmdline.first_stage_drop` 列出的模組（KANO：`8250_dw.ko`、`intel-lpss-pci.ko`、`intel-lpss.ko`；檢查訊息寫 LPSS UART）。這個名字被拿掉時，`NameError` 只在真正的 stage 2 建置才出現。initrd 的 `modules.load` 仍由 `devprofile.stage2_modules_load()` 刪掉同一份清單。`generic-x86` 與 `amd-hx370` 的 `first_stage_drop` 是空的。
- `tests/builder/undefined-names-test.py` 用標準庫 `symtable` 檢查 `builder/*.py`、`builder/lib/*.py`、`builder/kmod/*.py`、`builder/ifma/*.py`：執行期從全域讀到的名字都要在模組範圍有綁定，或是 builtin。用 `exec`、對 `globals()` 動態賦值，或 star import 的腳本必須列在 `ALLOW` 並寫理由（目前沒有這種腳本）。兩個底線開頭且結尾的名字都當成已綁定，所以沒有定義的 dunder 不會被這項檢查抓到。

### 保留公開主線的安裝修正

- 同步公開主線 `206978b`：建置前先檢查 libelf、libdw 與 OpenSSL 標頭，補上 `libdw-dev`／`elfutils-devel` 安裝提示，Docker 建置環境加入 `libdw-dev`。
- 同步公開主線 `33edf46`：新寫入 USB 時預設把剩餘空間給 `/data`；`--no-grow` 保留映像大小，`--keep-data` 不改 GPT。此行為僅在磁碟映像檔與 loop 裝置測過，沒有真實隨身碟或擴大後開機驗證，操作限制見 [README](../README.md)。
- `--keep-data` 的預檢改用不擴大分割區的計畫，避免顯示不適用的 userdata 擴大／寫零提示；加入三種 CLI 模式的計畫檢查。

### 驗證紀錄

- 2026-10-22：來源 `1309aec` 的五項遠端 CI 全數通過；harness 為 221 項測試、127 項 mutation baseline 測試及 130/130 個突變被抓到，沒有失敗、survivor、錯誤或逾時。另有 166 項韌體測試、11 項未綁定名字測試與 49 個韌體突變（56 次執行）通過驗證；範圍與限制見 [v0.2.3 軟體驗收紀錄](VERIFICATION-v0.2.3.md)。以下映像與 QEMU 結果是先前的建置紀錄。
- 建置來源 commit `7a7810c`（程式碼與 `acd0463` 相同，之後只改發行說明）；在建置主機上以 KANO profile 建置並跑 QEMU 自我測試：35 PASS、0 FAIL、0 SKIP；`IMAGE OK`。
- 映像 `googlebook-kano.img` 的 sha256：`191804eab8dd283ba8501c39f95326b9af4e411dd6e5d37cee00cc060fdc4a85`。這份映像用的是測試簽章金鑰的副本，只用來驗證，不是發行映像，不可寫進使用者的內建碟。
- 韌體檢查那一行：`firmware check: PASS; required: 4 modules, 0 firmware declarations; 645 modules; report: firmware-report.json; pins: 11, declared: 5, runtime: 6, conditional: 0, advisory: 0`；`firmware-report.json` 裡沒有建置主機路徑。
- 沒有新的實機（KANO）開機紀錄。
- 未綁定名字的檢查接在 `tests/builder/run.sh`，預期那一行是 `undefined-name tests:` 接通過數與 `0 failed`。

### 已知問題與限制

- 反向檢查只報告。退出碼取決於正向檢查、必要模組的 metadata 錯誤、載入閉包的輸入／I/O 錯誤、名稱裡的建置路徑（D1）、output guard、報告寫入失敗與參數錯誤。`ADVISORY` 行若被 output guard 扣下，檢查仍會失敗。
- `docs/HOW-IT-WORKS.md` 列出、模型尚未涵蓋的缺口：first-stage init 會套用 initrd 自己的 `modules.blocklist`，checker 不讀這份檔案；父模組載入失敗時已載入的依賴不會回滾，checker 視為整組都沒載；newc 裡先當硬連結、之後變成目錄；stage 2 改寫清單與 newc 解開的先後順序；`modules.dep` 缺少 head 的依賴仍被當作可載入；softdep、ueventd 的 modalias 載入、腳本條件、續行與 here-doc 都不建模。
- 文件寫日後（v0.2.4 之後）模型補齊才把反向檢查升為閘門。`advisory` 不為 0 時要逐行看 `ADVISORY firmware pin:`。

## English

v0.2.3 changes the layout of the release notes, and adds firmware checks at build time plus names used by the stage 2 self-tests. For v0.2.2 and earlier, see the full release history.

### Release-notes layout

- `docs/RELEASE-NOTES.md` holds only the current version. At each release the previous section is moved unchanged to the top of `docs/RELEASE-HISTORY.md`, just below the title, dropping only that section's status-comment line.
- The tag pipeline publishes the whole `docs/RELEASE-NOTES.md` verbatim as the release description (nothing is cut), then appends, after an empty line, an absolute link to `docs/RELEASE-HISTORY.md` at the same tag.

### Firmware checks

- No output from `builder/kmod/check-firmware.py` may contain a local build path. If a firmware name, a pinned `path`, a module label, or a hit declaration contains the build-root text, the check fails with `firmware name contains a local build path` and prints only a repr of the masked name. Diagnostic fields in `firmware-report.json` first scrub the build path to a logical name; data fields are not rewritten. If any JSON string still contains the build-root text at the final guard, the whole field is replaced with `diagnostic withheld: it contained a local build path`, and this run fails. Fields with no leftover build-root text are written as they are. If a `PINNED firmware:` or `ADVISORY firmware pin:` line still contains the build-root text, the whole check fails.
- The reverse check maps every `[[firmware]]` pin in the profile to `firmware=` declarations of modules in the load closure. In v0.2.3 this reverse check is advisory: a mismatch prints `ADVISORY firmware pin:` in the build log and is recorded under `advisories` in the report, without changing the exit code. The format of `requested_by` and `loaded_by` is still validated by the profile; a format error is still a profile error.
- `PASS` proves that the required firmware from the forward check is present, that metadata checks of required modules passed, and that no local path leaked. It does not prove that every pin is requested by a module that will actually load, nor that a pin with advisory 0 will be loaded on real hardware. At present the required modules of the `kano`, `generic-x86`, and `amd-hx370` profiles declare no firmware, and the drivers that actually declare firmware (`iwlwifi`, `btintel`, `xe`, `amdgpu`, SOF) are record-only (report-only), so a `PASS` does not mean those firmware pins were checked by this check.

### Stage 2 DROP and unbound names

- `builder/image.py` sets `DROP = devprofile.first_stage_drop(PROF)` again. The QEMU self-test uses it to confirm that the first stage did not load the modules listed in `cmdline.first_stage_drop` (KANO: `8250_dw.ko`, `intel-lpss-pci.ko`, `intel-lpss.ko`; the check message says LPSS UART). If that name is removed, a `NameError` appears only in a real stage 2 build. The initrd `modules.load` is still stripped of the same list by `devprofile.stage2_modules_load()`. `first_stage_drop` is empty for `generic-x86` and `amd-hx370`.
- `tests/builder/undefined-names-test.py` uses the standard-library `symtable` to check `builder/*.py`, `builder/lib/*.py`, `builder/kmod/*.py`, and `builder/ifma/*.py`: every name read from globals at run time must be bound in module scope or be a builtin. Scripts that use `exec`, assign dynamically into `globals()`, or star-import must be listed in `ALLOW` with a reason (there are currently no such scripts). Names that both start and end with two underscores are treated as bound, so an undefined dunder is not caught by this check.

### Installer fixes kept from the public main line

- Synced public main `206978b`: check for libelf, libdw, and OpenSSL headers before building, add `libdw-dev`/`elfutils-devel` install hints, and add `libdw-dev` to the Docker build environment.
- Synced public main `33edf46`: when writing a new USB, remaining space is given to `/data` by default; `--no-grow` keeps the image size, and `--keep-data` does not change the GPT. This behaviour has only been tested on disk image files and loop devices, not on a real USB stick or with a boot after growing; operational limits are in the [README](../README.md).
- The `--keep-data` precheck now uses the plan that does not grow partitions, so inapplicable userdata grow/zeroing hints are not shown; plan checks were added for the three CLI modes.

### Verification record

- 2026-10-22: all five remote CI jobs from source `1309aec` passed; the harness was 221 tests, 127 mutation baseline tests, and 130/130 mutants caught, with no failures, survivors, errors, or timeouts. A further 166 firmware tests, 11 unbound-name tests, and 49 firmware mutants (56 runs) passed verification; scope and limits are in the [v0.2.3 software verification record](VERIFICATION-v0.2.3.md). The image and QEMU results below are from earlier builds.
- Build source commit `7a7810c` (the code is the same as `acd0463`; only the release notes changed afterwards); built with the KANO profile on the build host and ran the QEMU self-tests: 35 PASS, 0 FAIL, 0 SKIP; `IMAGE OK`.
- sha256 of the `googlebook-kano.img` image: `191804eab8dd283ba8501c39f95326b9af4e411dd6e5d37cee00cc060fdc4a85`. This image uses a copy of the test signing keys, is for verification only, is not a release image, and must not be written to a user's internal disk.
- Firmware-check line: `firmware check: PASS; required: 4 modules, 0 firmware declarations; 645 modules; report: firmware-report.json; pins: 11, declared: 5, runtime: 6, conditional: 0, advisory: 0`; `firmware-report.json` contained no build-host path.
- There is no new hardware (KANO) boot record.
- The unbound-name check is hooked into `tests/builder/run.sh`; the expected line is `undefined-name tests:` followed by the pass count and `0 failed`.

### Known issues and limits

- The reverse check only reports. The exit code depends on the forward check, metadata errors of required modules, load-closure input/I/O errors, a build path in a name (D1), the output guard, a failure to write the report, and argument errors. If an `ADVISORY` line is withheld by the output guard, the check still fails.
- Gaps listed in `docs/HOW-IT-WORKS.md` that the model does not yet cover: first-stage init applies the initrd's own `modules.blocklist`, which the checker does not read; if a parent module fails to load, already-loaded dependencies are not rolled back, and the checker treats the whole group as not loaded; an entry in newc that is first a hard link and later becomes a directory; the order of stage 2 list rewrites versus unpacking newc; a missing head dependency in `modules.dep` is still treated as loadable; softdeps, ueventd modalias loads, script conditions, continuations, and here-docs are not modelled.
- The docs say the reverse check will be raised to a gate only after the model is completed in a later release (after v0.2.4). When `advisory` is not 0, read each `ADVISORY firmware pin:` line.

# Googlebook Anywhere v0.2.2

## 中文

v0.2.2 把已核准的 AMD HX 370 變更接到 v0.2.1 上（v0.2.1 與更早的內容見完整版本紀錄）。`amd-hx370` 仍是實驗 profile，只在 QEMU 驗證過，沒有在實體硬體上跑過。

- AX210 的 Wi-Fi 與藍牙韌體釘在 linux-firmware 20260810。
- `[modules]` 在 early-boot 依序載入 `bluetooth`、`btusb`、`snd_hda_codec_alc269`、`iwlmvm`、`snd_hda_intel`。allowlist 在 `profiles/_safety.toml`，kano 與 generic-x86 沒有這些列。
- `libminigbm_gralloc.so` 依 `tools/minigbm` 的配方重建，含 `backend_amdgpu`，並釘住 sha256、硬化旗標與 `tools/minigbm/NOTICES.txt`。
- CI 的 builder job 先安裝 `gcc` 與 `libc6-dev`，再以 `tester` 使用者執行測試。
- `tools/minigbm/build-libminigbm-gralloc.sh` 寫出的 `SOURCES.txt` 帶有 `output` 區塊，家目錄路徑寫成字面 `$HOME`。
- 第 1 階段在換上 ESP initrd 之前，以 `builder/kmod/check-firmware.py` 讀取全部模組 `.modinfo` 的 `firmware=` 宣告，並寫出 `<GBOS_OUT>/firmware-report.json`；這個檢查只對 profile 選用或 builder 加入的必要模組把關，這些模組缺韌體、metadata 讀不出來或不存在時會停止建置。目前 `kano`、`generic-x86` 與 `amd-hx370` 三個 profile 的必要模組都沒有宣告韌體，真正宣告韌體的驅動（`iwlwifi`、`btintel`、`xe`、`amdgpu`、SOF）都只記錄不攔截（report-only），所以 `PASS` 不代表這些韌體釘選已被這個檢查核對。

### 驗證紀錄

- 最終 head 以 CI 的全套指令驗收：私有樹與公開匯出樹各跑 py_compile、`tests/builder/run.sh`、probe、report、stick、update、make-maint、public-export、release-notes-gate、install 與 harness（harness 兩次），再加上從 `.gitlab-ci.yml` 取出的 package gate，分別用 mawk 與 gawk。程式碼的最後一個 commit `c4cad72`（之後只改文件）在 Linux 測試主機（`/bin/sh` 是 dash）實跑的結果：私有樹與公開匯出樹各 15/15 步驟 rc=0（builder 265 passed、probe 60、report 467、stick selftest 72/72、update selftest OK、update mutations 25/25 killed、make-maint 271、install-sh 102、kano-check 15、harness 兩次）；mawk 與 gawk 的 parsed package gate 在 notes 維持開發狀態時 rc=1，第 1 行與第 3 行翻成這一版的正式標題與 released 狀態後 rc=0；`make-public` 匯出 528 個檔案。
- `amd-hx370` 的 safe 選項載入重建的 gralloc（`backend_amdgpu`，sha256 釘在 `profiles/amd-hx370/profile.toml` 的 `[gralloc]`）。QEMU 自我測試開這個 safe 選項，畫面到設定精靈。native 選項沒有在 QEMU 開，因為 QEMU 沒有 amdgpu。QEMU 自我測試用的映像建自 v0.2.2 rebase 之前的 AMD 分支（映像 sha256 `65de4a4a3e1ed7b2372a26adf73a5b7b518bb0a3c53fd1d39fe0eeec6e0a5c5c`）；之後 builder 只多了建置時的模組韌體檢查（不改映像內容）與 minigbm 建置腳本的小修，`amd-hx370` 的 profile 與 gralloc 沒有改，v0.2.2 的 head 沒有重建這個映像。
- `kano` 與 `generic-x86` 的 profile 檔與 v0.2.1 相同（沒有 `[gralloc]`）；新的模組韌體檢查是以真實映像解開的分割區實測，沒有為這兩個 profile 重跑完整建置（`e2e`）。

### 已知問題與限制

- `amd-hx370` 的 native 項目從未在實機上跑過。出現黑畫面時改選 safe。
- `GBOS_MINIGBM` 要從 git repo 的 `tools/minigbm/build-libminigbm-gralloc.sh` 建。發佈包沒有這支腳本，只有 `tools/minigbm/NOTICES.txt`。
- `tools/minigbm/SOURCES.txt` 只記錄這一台建置機的重建，沒有第二台主機的比對。

## English

v0.2.2 lands the approved AMD HX 370 changes on top of v0.2.1 (for v0.2.1 and earlier, see the full release history). `amd-hx370` is still an experimental profile, verified only in QEMU, and has not been run on physical hardware.

- AX210 Wi-Fi and Bluetooth firmware are pinned to linux-firmware 20260810.
- `[modules]` loads `bluetooth`, `btusb`, `snd_hda_codec_alc269`, `iwlmvm`, and `snd_hda_intel` in order at early boot. The allowlist is in `profiles/_safety.toml`; kano and generic-x86 do not have these entries.
- `libminigbm_gralloc.so` is rebuilt from the recipe in `tools/minigbm`, including `backend_amdgpu`, and pins the sha256, hardening flags, and `tools/minigbm/NOTICES.txt`.
- The CI builder job installs `gcc` and `libc6-dev` first, then runs the tests as the `tester` user.
- `SOURCES.txt` written by `tools/minigbm/build-libminigbm-gralloc.sh` has an `output` block, with home-directory paths written as the literal `$HOME`.
- In stage 1, before the ESP initrd is replaced, `builder/kmod/check-firmware.py` reads every module `.modinfo` `firmware=` declaration and writes `<GBOS_OUT>/firmware-report.json`; this check only gates required modules selected by the profile or added by the builder, and stops the build if those modules are missing firmware, or if their metadata cannot be read or the module does not exist. At present the required modules of the `kano`, `generic-x86`, and `amd-hx370` profiles declare no firmware, and the drivers that actually declare firmware (`iwlwifi`, `btintel`, `xe`, `amdgpu`, SOF) are record-only (report-only), so a `PASS` does not mean those firmware pins were checked by this check.

### Verification record

- The final head was accepted with the full set of CI commands: on both the private tree and the public export tree, py_compile, `tests/builder/run.sh`, probe, report, stick, update, make-maint, public-export, release-notes-gate, install, and the harness (the harness twice), plus the package gate taken from `.gitlab-ci.yml`, run with both mawk and gawk. On the Linux test host (`/bin/sh` is dash), the last code commit `c4cad72` (docs only after that) ran as: 15/15 steps rc=0 on both the private tree and the public export tree (builder 265 passed, probe 60, report 467, stick selftest 72/72, update selftest OK, update mutations 25/25 killed, make-maint 271, install-sh 102, kano-check 15, harness twice); the parsed package gate with mawk and with gawk was rc=1 while the notes were still in development status, and rc=0 after line 1 and line 3 were flipped to this version's official title and released status; `make-public` exported 528 files.
- The `amd-hx370` safe option loads the rebuilt gralloc (`backend_amdgpu`, sha256 pinned in `[gralloc]` of `profiles/amd-hx370/profile.toml`). The QEMU self-test boots this safe option and reaches the setup wizard. The native option was not booted in QEMU, because QEMU has no amdgpu. The image used for the QEMU self-test was built from the AMD branch before the v0.2.2 rebase (image sha256 `65de4a4a3e1ed7b2372a26adf73a5b7b518bb0a3c53fd1d39fe0eeec6e0a5c5c`); afterwards the builder only added the build-time module firmware check (it does not change image contents) and a small fix in the minigbm build script, the `amd-hx370` profile and gralloc did not change, and the v0.2.2 head did not rebuild this image.
- The `kano` and `generic-x86` profile files are the same as in v0.2.1 (no `[gralloc]`); the new module firmware check was measured on partitions unpacked from a real image, and a full build (`e2e`) was not rerun for those two profiles.

### Known issues and limits

- The native option of `amd-hx370` has never been run on hardware. If the screen is black, choose safe instead.
- `GBOS_MINIGBM` has to be built from `tools/minigbm/build-libminigbm-gralloc.sh` in the git repo. The release archive does not include that script, only `tools/minigbm/NOTICES.txt`.
- `tools/minigbm/SOURCES.txt` only records the rebuild on this one build machine; there is no comparison from a second host.

# Googlebook Anywhere v0.2.1

## 中文

這一版多了一條安裝碟流程：從你自己建的 Googlebook 映像做出**一個**檔，開機後可以選「Install Googlebook to the internal disk」，把 Googlebook 裝到 KANO 的內建碟。另外，KANO 家族的內顯放行從 1 個 ID 擴到 12 個，新增一個 AMD 實驗 profile。測試映像自動關機（`GBOS_TEST_AUTOOFF`）已核准。硬體回報是 round-13 已核准的 `install/gbos-report.sh` 與 `tests/report/report-test.sh`。

### 安裝碟

- `install/make-installer-stick.sh` 只寫一個普通檔（旁邊有 `.sha256`），不開區塊裝置，也不需要 root。檔案含 Googlebook（到最後一個分割區為止）、512 MiB 的 XBOOTLDR（維護核心、initramfs，以及安裝、保留資料更新、兩個內建碟選項；沒有普通 Maintenance 殼層）、7936 MiB（8321499136 bytes）的 ext4 `kano-maint`（擁有者 uid 0：`gbos-install` 與服務、`gbos-update.py`、pristine、`module-blacklist.txt`、`builtin-initcalls.txt`）。
- 成功時印 `minimum_stick_sectors`。預設檔案就是這個大小（512-byte 磁區），可以稀疏存放。Googlebook 複製到 LBA 37244880 的代表映像是 54546417 磁區、27927765504 bytes。報 28.0 GB 的隨身碟是 28000000000 bytes（28×10^9），裝得下這份檔。`write-usb.sh` 拒絕比映像檔還小的碟。別的映像用它自己印出的 `minimum_stick_sectors`。
- 寫進隨身碟仍用 `install/write-usb.sh`：只接受 USB 整顆碟、要輸入序號、寫完回讀，備份 GPT 在碟尾。不要加 `--keep-data`。
- 維護系統已經在檔案裡。開機後選安裝項目即可，不必再跑 `setup-stick.sh`。
- `install.sh` 再 `write-usb.sh` 寫出的仍是沒有維護系統的 Googlebook 隨身碟。裝到內建碟要用這個安裝碟檔。見 README 與 docs/INSTALL-INTERNAL.md。
- Linux 測試主機上用 QEMU 測試 `make-installer-stick.sh` 做出的檔（沒有把 ext4 注入那份檔）：`tests/stick/qemu-install.py --asis` 對開機副本本身核對 sha256、以 `snapshot=on` 原樣開機（不改選單或 loader default），印出 `AS-IS ACCEPTANCE OK (40/40)`；`tests/stick/qemu-install.py --produced` 則在核對交付選單後，把開機副本的 loader default 改指額外序列埠測試項目，分開印出 `STICK INSTALLER TEST OK (98/98)`。來源檔案的 sha256 在兩次測試前後皆與公布的 `.sha256` 相同。那不是在真的 KANO 上安裝。

### KANO 家族：內顯放行從 1 個 ID 擴到 12 個

v0.2.0 的 KANO profile 只放行一個內顯 ID（`xe.force_probe=46a6`），所以只在 `8086:46a6` 的 KANO SKU 上能用（i7-1260P，以及 coreboot 列出的 i5-1240P、i7-1280P）。其他 KANO SKU 的內顯在 `xe_pci_probe()` 被以 `-ENODEV` 拒絕，而 lapis 沒有備援的 DRM/fbdev 驅動，結果是黑畫面或凍結。v0.2.1 把 `profiles/kano/profile.toml` 的 `xe.force_probe` 換成 12 個 PCI ID：

`46a6,46a3,46a8,4626,4628,46b2,46b3,a721,a7a1,a7a9,a7ac,a7ad`

- `46a6` 排在最前面，不使用萬用字元 `*`。
- 這 12 個涵蓋 12 代 ADL-P/U 與 13 代 RPL-U，含單通道記憶體變體（`4626`、`4628`）。
- 7 個 ID（`46a6`、`46a8`、`4626`、`4628`、`46b3`、`a7a1`、`a7a9`）由 SKU 表直接對到 KANO 零售型號；另外 5 個（`46a3`、`46b2`、`a721`、`a7ac`、`a7ad`）只是核心 ADL-P／RPL-U ID 巨集裡的平台候選，KANO 零售對照尚未確認。
- 沒有 SKU 列的 ADL-P ID、ADL-N、RPL-S，以及 RPL-P 的 ID 都不在名單裡。
- 13 代 CP714-2WN（Zydron）共用 KANO 主機板，但音效走 Raptor Lake 拓撲，另補 `intel/sof/community/sof-rpl.ri` 與 `intel/sof-tplg/sof-rpl-max98373-nau8825.tplg`。

只有驗證機 Acer Chromebook Spin 714（KANO）的 Alder Lake-P 工程樣機、內顯 `8086:46a6` 是實機驗過的。**新放行的 11 個 ID 與 13 代音效都還沒在任何實機上驗證過**，預期能修好原本黑畫面的 SKU。

### AMD HX 370（實驗性，`amd-hx370`）

- 新的實驗 profile，從來沒有在實體硬體上跑過。
- 提供兩個開機項目：預設「safe」不載入 `amdgpu`；另一個「native amdgpu (experimental)」載入原生 `amdgpu`。
- 用自建核心時（有設 `GBOS_DEV_KERNEL_DIR`），builder 會先檢查核心設定；只要設定讓系統可以寫入 EFI 變數或韌體，就停下來拒絕，不會做出映像。
- 只在 QEMU 驗證過。釘選核心 `kernel/common` `3938c8d97142d5cf31543aa96f864a2cf832dda0`。
- 若機器開著 Secure Boot，改設定前先備份 BitLocker 復原金鑰，否則可能無法解密。
- 合成的壓縮尾（gzip 尾端沒有 `IKCFG_ED`、bzip2 尾、xz 的 `"none"` 夾具，以及「最多少 1 byte」）不在這個閘門的威脅模型裡。見 docs/SAFETY.md。

### 新工具

- **硬體回報**（round-13 已核准，`install/gbos-report.sh`，測試 `tests/report/report-test.sh`）：`install/gbos-report.sh` 產生可以直接貼上回報單的報告，不含自由文字，不含序號。
- **測試映像自動關機**（`GBOS_TEST_AUTOOFF`，開發者用，已核准）：v2g 起，查詢錯誤不再當成 nonce 不存在；刪除失敗就停在 `resize.f2fs`、`fsck.f2fs` 與 ESP 寫入之前。v2g 之後的這一版再比對複製後的 p1：核心看到的起點與長度必須等於新的 userdata，讀不到或不相等就停止，不進檔案系統。新的 p1 比要複製的 userdata 短，也在 userdata 複製之前停止。`install.sh` 不接受這個開關。

### 相容性

哪些機器可以裝、各機型的支援程度，以及還沒實機驗證的項目，見 docs/COMPATIBILITY.md（英文 docs/COMPATIBILITY.en.md）。排錯見 docs/TROUBLESHOOTING.md。

### 驗證紀錄

- KANO profile 與 builder 測試（`tests/builder/profile-test.py`、`tests/builder/run.sh`）要 0 failed。profile 測試會擋下 12 個 ID 少列／多列、重複、大小寫不符、`46a6` 不在第一個，以及出現萬用字元 `*` 的漂移。
- KANO 開機命令列：核心上限 1973 bytes，builder 再保留 64 bytes 餘裕（限制 1909 bytes）。debug 1879、quiet 1787；三個 `console=` 還原後是 1969 bytes，超過限制，所以維持關閉。
- 硬體回報：`bash tests/report/report-test.sh`，0 failed。
- 自動關機與 harness：`tests/harness/run.sh` 用 strict runner，0 survived、0 errors。
- 安裝碟：`AS-IS ACCEPTANCE OK (40/40)`、`STICK INSTALLER TEST OK (98/98)`。

### 已知問題與限制

- **KANO 待機**：仍是 v0.2.0 的 `gbos_wakefilter.ko`（改寫未核准，不在這一版）。電源鍵沒有喚醒系統時丟掉 `KEY_WAKEUP`。KANO 實機上闔蓋 300 秒期間暗中喚醒 10 次，螢幕都沒亮；螢幕關閉時按電源鍵會亮、開蓋會亮螢幕。**已知問題**：螢幕關著時按鍵盤可能叫不醒螢幕（喚醒那一下按鍵送到 Android 之前，模組已經把 `KEY_WAKEUP` 丟掉了），請用電源鍵或開合上蓋。v0.2.0 發行說明寫的「預計 v0.2.1」沒有進這一版。
- KANO：沒有進到 S0ix（待機時 CPU 已進最深的省電狀態，但平台沒有），所以自動旋轉、光感測、USB-C 的 EC 功能仍關閉。
- **內建相機**：開發中，預設關，Android 上未驗證（in development, off by default, not verified on Android）。
- KANO 的內建碟「保留資料更新」還沒在實機上跑過，只在 QEMU 驗證；更新前請照 docs/INSTALL-INTERNAL.md 備份。
- KANO 新放行的 11 個內顯 ID（`46a6` 以外）與 13 代音效都還沒在實機上驗證過。v0.2.0 只放行內顯 `46a6`；其他內顯 ID 的 SKU 會黑畫面（未在這台開過的零售與 coreboot 列出的 SKU 為推論）。
- **CPU 需求**：先前寫的「只需要 AVX」不正確。lapis 的 `/init` 和許多系統函式庫不先檢查 CPU 就用 AVX2、GFNI、AVX-VNNI、SHA-NI（`libcrypto` 另用 256-bit VAES），預期只有 Intel 第 12 代及更新、AMD Zen 5 及更新能用（第 11 代及更早、Zen 4 及更早預期會失敗），而且只在 KANO（Intel 第 12 代）實機驗證過。另有 16 個含 Rust 程式碼的 ELF 檔（其中 `libzmij` 3 份、`ectool` 2 份）含 KANO 和 Zen 5 都沒有的 AVX-IFMA 指令（只在把浮點數轉成文字時用到），碰到時那個程式會閃退，目前沒遇過。見 docs/COMPATIBILITY.md「CPU 最低需求」。
- generic-x86 還沒在任何實體電腦上開過；沒有 GPU 加速；Wi-Fi、音效等需要機型韌體的功能大多不能用。內建碟是 eMMC 的電腦，Googlebook 看得到那顆碟（不要對它格式化）。
- `amd-hx370` 從未在實體硬體上跑過。
- 其他見 README「現況」與 docs/STATUS-KANO.md。

## English

This release adds an installer-stick flow: from a Googlebook image you built yourself it makes **one** file, and after boot you can choose "Install Googlebook to the internal disk" to install Googlebook on the KANO internal disk. The iGPU allowlist for the KANO family also grows from 1 ID to 12, and an experimental AMD profile is added. Automatic shutdown of test images (`GBOS_TEST_AUTOOFF`) was approved. Hardware reports are the already-approved round-13 `install/gbos-report.sh` and `tests/report/report-test.sh`.

### Installer stick

- `install/make-installer-stick.sh` writes only an ordinary file (with a `.sha256` beside it); it does not open a block device and does not need root. The file contains Googlebook (up to the last partition), a 512 MiB XBOOTLDR (maintenance kernel, initramfs, and the install, keep-data update, and two internal-disk options; no ordinary Maintenance shell), and a 7936 MiB (8321499136 bytes) ext4 `kano-maint` (owner uid 0: `gbos-install` and services, `gbos-update.py`, pristine, `module-blacklist.txt`, `builtin-initcalls.txt`).
- On success it prints `minimum_stick_sectors`. The default file is that size (512-byte sectors) and can be stored sparsely. The representative image, with Googlebook copied to LBA 37244880, is 54546417 sectors, 27927765504 bytes. A stick advertised as 28.0 GB is 28000000000 bytes (28×10^9) and can hold this file. `write-usb.sh` refuses a disk smaller than the image file. Other images use the `minimum_stick_sectors` they themselves print.
- Writing to a USB stick still uses `install/write-usb.sh`: it accepts only a whole USB disk, asks for the serial number, reads back after writing, and places the backup GPT at the end of the disk. Do not add `--keep-data`.
- The maintenance system is already in the file. After boot, just choose the install entry; you do not need to run `setup-stick.sh` again.
- What `install.sh` then `write-usb.sh` writes is still a Googlebook USB stick without the maintenance system. To install to the internal disk, use this installer-stick file. See the README and docs/INSTALL-INTERNAL.md.
- On a Linux test host, the file produced by `make-installer-stick.sh` was tested in QEMU (without injecting ext4 into that file): `tests/stick/qemu-install.py --asis` checks the sha256 of the boot copy itself, boots it as-is with `snapshot=on` (without changing the menu or the loader default), and prints `AS-IS ACCEPTANCE OK (40/40)`; `tests/stick/qemu-install.py --produced` checks the delivered menu, then points the boot copy's loader default at an extra serial-port test entry, and prints `STICK INSTALLER TEST OK (98/98)` separately. The source file's sha256 matched the published `.sha256` before and after both tests. That is not an install on a real KANO.

### KANO family: iGPU allowlist grows from 1 ID to 12

The v0.2.0 KANO profile allowed only one iGPU ID (`xe.force_probe=46a6`), so it only worked on KANO SKUs with `8086:46a6` (i7-1260P, and the i5-1240P and i7-1280P listed by coreboot). On other KANO SKUs the iGPU is rejected with `-ENODEV` in `xe_pci_probe()`, and lapis has no fallback DRM/fbdev driver, so the result is a black screen or a freeze. v0.2.1 replaces `xe.force_probe` in `profiles/kano/profile.toml` with 12 PCI IDs:

`46a6,46a3,46a8,4626,4628,46b2,46b3,a721,a7a1,a7a9,a7ac,a7ad`

- `46a6` is listed first; the wildcard `*` is not used.
- These 12 cover 12th-gen ADL-P/U and 13th-gen RPL-U, including single-channel memory variants (`4626`, `4628`).
- Seven IDs (`46a6`, `46a8`, `4626`, `4628`, `46b3`, `a7a1`, `a7a9`) map directly from the SKU table to retail KANO models; the other five (`46a3`, `46b2`, `a721`, `a7ac`, `a7ad`) are only platform candidates in the kernel ADL-P/RPL-U ID macros, and the retail KANO mapping has not been confirmed.
- ADL-P IDs with no SKU row, ADL-N, RPL-S, and RPL-P IDs are not on the list.
- The 13th-gen CP714-2WN (Zydron) shares the KANO board, but audio uses a Raptor Lake topology, so `intel/sof/community/sof-rpl.ri` and `intel/sof-tplg/sof-rpl-max98373-nau8825.tplg` are added.

Only the validation machine, an Acer Chromebook Spin 714 (KANO) Alder Lake-P engineering sample with iGPU `8086:46a6`, has been verified on hardware. **The 11 newly allowed IDs and the 13th-gen audio have not been verified on any hardware**, and are expected to fix SKUs that previously got a black screen.

### AMD HX 370 (experimental, `amd-hx370`)

- A new experimental profile that has never been run on physical hardware.
- It provides two boot entries: the default "safe" does not load `amdgpu`; the other, "native amdgpu (experimental)", loads native `amdgpu`.
- When a custom kernel is used (`GBOS_DEV_KERNEL_DIR` is set), the builder first checks the kernel config; if the config would let the system write EFI variables or firmware, it stops and refuses, and no image is produced.
- Verified only in QEMU. The kernel is pinned to `kernel/common` `3938c8d97142d5cf31543aa96f864a2cf832dda0`.
- If the machine has Secure Boot on, back up the BitLocker recovery key before changing settings, or you may be unable to decrypt.
- Synthetic compression tails (a gzip tail without `IKCFG_ED`, a bzip2 tail, an xz `"none"` fixture, and "at most 1 byte short") are outside this gate's threat model. See docs/SAFETY.md.

### New tools

- **Hardware report** (approved in round-13, `install/gbos-report.sh`, tests `tests/report/report-test.sh`): `install/gbos-report.sh` produces a report that can be pasted into a report form, with no free text and no serial numbers.
- **Automatic shutdown of test images** (`GBOS_TEST_AUTOOFF`, for developers, approved): from v2g, a query error is no longer treated as a missing nonce; a delete failure stops before `resize.f2fs`, `fsck.f2fs`, and the ESP write. This release after v2g also compares p1 after the copy: the start and length seen by the kernel must equal the new userdata; if they cannot be read or are not equal, it stops and does not enter the filesystem. If the new p1 is shorter than the userdata to be copied, it also stops before the userdata copy. `install.sh` does not accept this switch.

### Compatibility

Which machines it can be installed on, how far each model is supported, and what has not been verified on hardware are in docs/COMPATIBILITY.md (English: docs/COMPATIBILITY.en.md). Troubleshooting is in docs/TROUBLESHOOTING.md (English: docs/TROUBLESHOOTING.en.md).

### Verification record

- The KANO profile and builder tests (`tests/builder/profile-test.py`, `tests/builder/run.sh`) must have 0 failed. The profile tests catch drift of the 12 IDs (too few, too many, duplicates, wrong case, `46a6` not first, and a wildcard `*`).
- KANO boot command line: the kernel limit is 1973 bytes, and the builder keeps a further 64-byte margin (limit 1909 bytes). debug is 1879, quiet is 1787; restoring the three `console=` arguments makes 1969 bytes, which exceeds the limit, so they stay off.
- Hardware report: `bash tests/report/report-test.sh`, 0 failed.
- Automatic shutdown and the harness: `tests/harness/run.sh` uses the strict runner, 0 survived, 0 errors.
- Installer stick: `AS-IS ACCEPTANCE OK (40/40)`, `STICK INSTALLER TEST OK (98/98)`.

### Known issues and limits

- **KANO standby**: still the v0.2.0 `gbos_wakefilter.ko` (the rewrite was not approved and is not in this release). `KEY_WAKEUP` is dropped when the power button did not wake the system. On KANO hardware, the lid was closed for 300 seconds with 10 dark wakeups, and the screen never came on; with the screen off, the power button turns it on, and opening the lid turns the screen on. **Known issue**: pressing the keyboard while the screen is off may not wake the screen (the module has already dropped `KEY_WAKEUP` before that wake key reaches Android); use the power button or open and close the lid. The "expected in v0.2.1" wording in the v0.2.0 release notes did not land in this release.
- KANO: it does not reach S0ix (the CPU reaches its deepest power-saving state in standby, but the platform does not), so auto-rotate, the light sensor, and USB-C EC functions stay off.
- **Built-in camera**: in development, off by default, not verified on Android.
- Keep-data updates of the KANO internal disk have not been run on hardware, only in QEMU; back up first as in docs/INSTALL-INTERNAL.md.
- The 11 newly allowed KANO iGPU IDs (other than `46a6`) and the 13th-gen audio have not been verified on hardware. v0.2.0 allowed only iGPU `46a6`; SKUs with other iGPU IDs get a black screen (for retail SKUs and the SKUs listed by coreboot that were never booted on this machine, this is an inference).
- **CPU requirements**: the earlier wording "AVX is enough" is incorrect. lapis `/init` and many system libraries use AVX2, GFNI, AVX-VNNI, and SHA-NI without checking the CPU first (`libcrypto` also uses 256-bit VAES). Only Intel 12th gen and newer, and AMD Zen 5 and newer, are expected to work (11th gen and earlier, and Zen 4 and earlier, are expected to fail), and this has only been verified on hardware on KANO (Intel 12th gen). There are also 16 ELFs with Rust code (including 3 copies of `libzmij` and 2 of `ectool`) that contain AVX-IFMA instructions which neither KANO nor Zen 5 have (used only when converting a floating-point number to text); that program will crash if it hits them, and this has not been observed so far. See docs/COMPATIBILITY.md, "Minimum CPU" (English: docs/COMPATIBILITY.en.md).
- generic-x86 has not been booted on any physical computer; there is no GPU acceleration; functions that need model firmware, such as Wi-Fi and audio, mostly do not work. On a computer whose internal disk is eMMC, Googlebook can see that disk (do not format it).
- `amd-hx370` has never been run on physical hardware.
- See also the README "Current status" section and docs/STATUS-KANO.md.

---

# Googlebook Anywhere v0.2.0

## 中文

第二個版本：**修好新使用者建置會失敗的問題**，加上通用 x86 的實驗版、機型 profile、保留資料的更新，以及 KANO 的充電顯示與待機修正。

**這個下載檔只有腳本與文件，不含任何 Google 映像或韌體。** 使用方式與 v0.1.0 相同，見 README。

### 先看這個：v0.1.0 的新使用者建置會失敗

ci.android.com 把下載轉到一個 300 秒後失效的簽章網址，而 `install.sh` 第 2 步要從那裡下載 15 個檔案，一般網路要超過 5 分鐘，
於是在第 2 步以 `HTTP Error 400` 停止（2026-10-13 重現兩次）。開發機因為有快取一直沒遇到。v0.2.0 每 120 秒重新取得簽章網址，
被拒時再取一次（`base/gbos_base.py`，測試 `tests/builder/fetch-zip-test.py`）。**用 v0.1.0 的人請直接改用 v0.2.0。**

### 新功能

- **一般 x86 電腦（實驗性）**：`profiles/generic-x86`，給 Googlebook 核心沒有 GPU 驅動的 x86-64 UEFI 電腦（AMD、較舊的 Intel）（v0.2.1 更正：較舊的 Intel 預期因 CPU 指令不足而無法開機，見 docs/COMPATIBILITY.md「CPU 最低需求」）。
  畫面用韌體的 framebuffer（`gbos_efifb.ko`，釘選建置），繪圖用 CPU（SwiftShader，從 Cuttlefish 公開建置取得並核對 SHA-256）。
  建置：`GBOS_PROFILE=profiles/generic-x86 install/install.sh --work ~/gbos-generic`。**只在 QEMU 驗證過**，見 README「其他 x86-64 電腦」。
- **唯讀相容性檢查** `install/gbos-probe.sh`：在目標電腦上的任何 Linux 執行，列出 Googlebook 有沒有它的驅動，並產生 profile 草稿。
- **機型 profile**：`profiles/<機型>/profile.toml`；全專案的安全底線在 `profiles/_safety.toml`（每個 profile 都必須封鎖的 57 個模組）。
- **保留資料的更新**：隨身碟使用者 `install/update.sh`（`write-usb.sh --keep-data`）；安裝到內建碟的人用安裝碟的
  「Update Googlebook on the internal disk (keep data)」。新版本寫進另一個 A/B slot，`/data` 保留，舊版本留在選單上。
  見 docs/UPGRADE.md。
- **KANO**：
  - 「充電中」圖示：ACPI 充電器驅動 `ac.ko`（只讀 ACPI，不送 EC 指令）。KANO 實機驗證過。
  - 待機：`gbos_wakefilter.ko` 讓暗中喚醒不再亮螢幕。KANO 實機上闔蓋 300 秒期間暗中喚醒 10 次，螢幕都沒亮；螢幕關閉時按電源鍵會亮、開蓋會亮螢幕。
  - 內建相機：做成機型選項（`camera.libcamera`，預設關），開發中。
  - 拿掉了 plain 開機選項。

### 驗證紀錄（發版前在開發機上跑過）

- 新使用者完整流程：KANO 與 generic-x86 各一次（官方 zip → 新 AVB 金鑰 → 映像 → 兩個 QEMU 自我測試），全部 PASS。
- 更新：從 v0.1.0 的使用者映像保留資料更新到 v0.2，再更新第二次（QEMU 29/29）；安裝碟的更新情境，用真隨身碟的維護系統（QEMU 55/55）；
  更新引擎的 selftest 與 mutation 檢查（每個列出的 mutant 都被測試抓到）。
- KANO 實機（2026-10-13，隨身碟上的 v0.2 映像）：充電顯示、闔蓋待機（暗中喚醒不亮螢幕）、螢幕關閉時電源鍵與開蓋會亮螢幕。
- CI（每次 push）：shellcheck／py_compile、builder 快速測試、安裝與寫入的防呆測試、安裝碟核對邏輯、harness 防呆與 mutation 檢查。

### 已知問題與限制

- **KANO：螢幕關著時按鍵盤可能叫不醒螢幕**（喚醒那一下按鍵送到 Android 之前，`gbos_wakefilter` 已經把 `KEY_WAKEUP` 丟掉了）。
  請用電源鍵或開合上蓋。修正正在開發與審查（不在這一版裡），預計 v0.2.1。
- KANO：沒有進到 S0ix（待機時 CPU 已進最深的省電狀態，但平台沒有），所以自動旋轉、光感測、USB-C 的 EC 功能仍關閉。
- KANO 的內建碟「保留資料更新」還沒在實機上跑過，只在 QEMU 驗證；更新前請照 docs/INSTALL-INTERNAL.md 備份。
- generic-x86 還沒在任何實體電腦上開過；沒有 GPU 加速；Wi-Fi、音效等需要機型韌體的功能大多不能用。內建碟是 eMMC 的電腦，
  Googlebook 看得到那顆碟（不要對它格式化）。
- 其他見 README「現況」與 docs/STATUS-KANO.md。

## English

Second release: **fixes the new-user build failure**, and adds an experimental generic x86 edition, model profiles, keep-data updates, plus KANO charging display and standby fixes.

**This download contains only scripts and documentation, not any Google image or firmware.** Usage is the same as v0.1.0; see the README.

### Read this first: the v0.1.0 new-user build fails

ci.android.com redirects the download to a signed URL that expires after 300 seconds, and step 2 of `install.sh` has to download 15 files from there. On a typical network that takes more than 5 minutes,
so step 2 stops with `HTTP Error 400` (reproduced twice on 2026-10-13). Developer machines never hit this because they had a cache. v0.2.0 refreshes the signed URL every 120 seconds,
and fetches it again on a refusal (`base/gbos_base.py`, tests `tests/builder/fetch-zip-test.py`). **Anyone using v0.1.0 should switch to v0.2.0.**

### New features

- **Regular x86 computers (experimental)**: `profiles/generic-x86`, for x86-64 UEFI computers whose Googlebook kernel has no GPU driver (AMD, older Intel) (corrected in v0.2.1: older Intel is expected not to boot because of missing CPU instructions; see docs/COMPATIBILITY.md, "Minimum CPU", and docs/COMPATIBILITY.en.md).
  The display uses the firmware framebuffer (`gbos_efifb.ko`, a pinned build), and drawing uses the CPU (SwiftShader, taken from a public Cuttlefish build and checked against SHA-256).
  Build: `GBOS_PROFILE=profiles/generic-x86 install/install.sh --work ~/gbos-generic`. **Verified only in QEMU**; see the README, "Other x86-64 computers".
- **Read-only compatibility probe** `install/gbos-probe.sh`: run it on any Linux on the target computer; it lists whether Googlebook has a driver for the hardware, and produces a profile draft.
- **Model profiles**: `profiles/<model>/profile.toml`; the project-wide safety baseline is in `profiles/_safety.toml` (57 modules that every profile must block).
- **Keep-data updates**: USB-stick users use `install/update.sh` (`write-usb.sh --keep-data`); people who installed to the internal disk use
  "Update Googlebook on the internal disk (keep data)" on the installer stick. The new version is written to the other A/B slot, `/data` is kept, and the old version stays on the menu.
  See docs/UPGRADE.md.
- **KANO**:
  - "Charging" icon: ACPI charger driver `ac.ko` (read-only ACPI, no EC commands). Verified on KANO hardware.
  - Standby: `gbos_wakefilter.ko` stops dark wakeups from turning the screen on. On KANO hardware, the lid was closed for 300 seconds with 10 dark wakeups, and the screen never came on; with the screen off, the power button turns it on, and opening the lid turns the screen on.
  - Built-in camera: made a model option (`camera.libcamera`, off by default), in development.
  - The plain boot entry was removed.

### Verification record (run on the development machine before the release)

- Full new-user flow: once each for KANO and generic-x86 (official zip → new AVB keys → image → two QEMU self-tests), all PASS.
- Updates: a keep-data update from a v0.1.0 user image to v0.2, then a second update (QEMU 29/29); installer-stick update scenarios, using the maintenance system from a real USB stick (QEMU 55/55);
  update-engine selftests and mutation checks (every listed mutant was caught by the tests).
- KANO hardware (2026-10-13, v0.2 image on a USB stick): charging display, lid-closed standby (dark wakeups did not turn the screen on), and with the screen off the power button and opening the lid turn the screen on.
- CI (on every push): shellcheck/py_compile, builder quick tests, install and write safety tests, installer-stick checking logic, harness safety and mutation checks.

### Known issues and limits

- **KANO: pressing the keyboard while the screen is off may not wake the screen** (`gbos_wakefilter` has already dropped `KEY_WAKEUP` before that wake key reaches Android).
  Use the power button or open and close the lid. A fix is under development and review (not in this release), expected in v0.2.1.
- KANO: it does not reach S0ix (the CPU reaches its deepest power-saving state in standby, but the platform does not), so auto-rotate, the light sensor, and USB-C EC functions stay off.
- Keep-data updates of the KANO internal disk have not been run on hardware, only in QEMU; back up first as in docs/INSTALL-INTERNAL.md.
- generic-x86 has not been booted on any physical computer; there is no GPU acceleration; functions that need model firmware, such as Wi-Fi and audio, mostly do not work. On a computer whose internal disk is eMMC,
  Googlebook can see that disk (do not format it).
- See also the README "Current status" section and docs/STATUS-KANO.md.

---

# Googlebook Anywhere v0.1.0

## 中文

第一個版本：把 Google 官方 Googlebook（lapis，build 16452207）轉成 Acer Chromebook Spin 714（KANO）可開機的隨身碟映像。

**這個下載檔只有腳本與文件，不含任何 Google 映像或韌體。** 執行 `install/install.sh`（Linux，或 Windows 的 WSL2）或
`install/docker-install.sh`（macOS 的 Docker Desktop；Windows 上也要在 WSL 裡執行），會從 Google 官方下載映像並在你的電腦上建置。
開發用的 `tools/`（實機 harness、發版腳本）與 `tests/harness/` 不在這個下載檔裡，只在 git repo。

### 驗證紀錄（發版前在開發機上跑過）

- 新使用者完整流程（官方 zip → 新 AVB 金鑰 → 映像 → 兩個 QEMU 自我測試）：全部 PASS。
- 預設映像（quiet、無 adb）寫到隨身碟、空白 /data，在 KANO 實機開到歡迎畫面（SetupWizard、BOOT_COMPLETED）。
- 可重現性：開發者設定重建的映像與實機驗證過的版本，每個分割區與 ESP 檔案相同（除了刻意變更的開機選單設定）。
- 開了 adb 的開發者 build（KANO 實機）：`ro.adb.secure=1`、只聽 TCP 5555；沒登記的金鑰被拒（`unauthorized`，沒有授權對話框），
  登記的金鑰是 `uid=2000(shell)`。builder 寫進 vendor 的 `ro.debuggable=1` 沒有生效，實機讀到 `ro.debuggable=0`（見 SAFETY.md）。
- CI（每次 push）：shellcheck／py_compile、builder 快速測試、`install.sh` 參數測試、write-usb 的拒絕測試與部分防呆（用 loop 假碟的
  案例在 CI 容器裡 SKIP，在 Linux 開發機上跑過）、韌體檢查、安裝碟核對邏輯的 selftest、harness 的防呆測試與 mutation 檢查。

### 這一版的防呆

- `write-usb.sh`：寫入前就要有 `sgdisk`；備份 GPT 由寫入程式在同一個獨占開啟的裝置上搬到碟尾並核對；沒做過 QEMU 自我測試的映像要多輸入 `untested`。
- `install.sh`：重用工作目錄前比對建置設定（含 `GBOS_DEFAULT_ENTRY`、`GBOS_LOADER_EDITOR`）與原始碼內容摘要，不同就停止。
- `docker-install.sh`：macOS 內建的 bash 3.2 可用；路徑不能含 `:`；Linux 主機的 KVM 群組會帶進容器。
- `kano-check.sh`：認不出 CPU 或韌體時是 `UNKNOWN`，不會給 `GO`。

### 已知限制

見 README「現況」與 docs/STATUS-KANO.md：自動旋轉、光感測、充電中圖示、鍵盤背光調整、內建相機不可用；觸控螢幕點擊、
耳機孔、USB-C 資料／DisplayPort 未在實機驗證。只支援 KANO（量產版）。

## English

First release: turns official Google Googlebook (lapis, build 16452207) into a bootable USB-stick image for the Acer Chromebook Spin 714 (KANO).

**This download contains only scripts and documentation, not any Google image or firmware.** Run `install/install.sh` (Linux, or WSL2 on Windows) or
`install/docker-install.sh` (Docker Desktop on macOS; on Windows this must also be run inside WSL), which downloads the official image from Google and builds it on your computer.
Developer `tools/` (hardware harness, release scripts) and `tests/harness/` are not in this download, only in the git repo.

### Verification record (run on the development machine before the release)

- Full new-user flow (official zip → new AVB keys → image → two QEMU self-tests): all PASS.
- The default image (quiet, no adb) written to a USB stick, with empty /data, reached the welcome screen on KANO hardware (SetupWizard, BOOT_COMPLETED).
- Reproducibility: an image rebuilt with the developer settings matched the hardware-verified version in every partition and ESP file (except boot-menu settings that were changed on purpose).
- Developer build with adb enabled (KANO hardware): `ro.adb.secure=1`, listening only on TCP 5555; an unregistered key was rejected (`unauthorized`, no authorization dialog),
  and a registered key was `uid=2000(shell)`. The `ro.debuggable=1` that the builder writes into vendor did not take effect; the hardware read `ro.debuggable=0` (see SAFETY.md).
- CI (on every push): shellcheck/py_compile, builder quick tests, `install.sh` argument tests, write-usb refusal tests and some safety checks (the loop-fake-disk
  cases SKIP in the CI container and were run on the Linux development machine), firmware checks, the installer-stick checking-logic selftest, and harness safety and mutation checks.

### Safeguards in this release

- `write-usb.sh`: `sgdisk` must be present before writing; the backup GPT is moved to the end of the disk and checked by the writer on the same exclusively opened device; an image that has not had the QEMU self-tests must also type `untested`.
- `install.sh`: before reusing a work directory it compares the build settings (including `GBOS_DEFAULT_ENTRY` and `GBOS_LOADER_EDITOR`) and a digest of the source contents, and stops if they differ.
- `docker-install.sh`: works with the built-in bash 3.2 on macOS; paths must not contain `:`; the Linux host's KVM group is passed into the container.
- `kano-check.sh`: if the CPU or firmware cannot be recognized the result is `UNKNOWN`, never `GO`.

### Known limits

See the README "Current status" section and docs/STATUS-KANO.md: auto-rotate, the light sensor, the charging icon, keyboard backlight adjustment, and the built-in camera are not available; touchscreen taps,
the headphone jack, and USB-C data/DisplayPort have not been verified on hardware. Only KANO (production) is supported.
