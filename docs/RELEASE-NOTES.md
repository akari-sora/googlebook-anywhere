# Googlebook Anywhere v0.3.8

<!-- release-status: released -->

## 中文

這一版只修一個錯誤：使用 `generic-x86`、`rog-ally` 或 `amd-hx370` 映像時，整台電腦可能突然凍結。沒有新的機型支援，也沒有新功能。

**誰需要更新。** 使用這三種映像的人，請重新建置映像，再更新系統。自己做的機型設定裡如果有 `stack = "gop-swiftshader"`，也一樣要更新。`kano` 不使用出錯的驅動程式：已經是 v0.3.7 的 `kano`，這一版除了版本號之外沒有改變。

**只跑 `git pull` 不夠。** 這個錯誤在映像裡，不在更新程式裡，所以要重新建置映像並更新系統，才會修好。

**更新之前請先備份。** 更新的設計是保留資料，但這一版還沒有在實體電腦上更新過，所以請先把重要的檔案複製到別的地方。不要用 Etcher 或 Rufus 寫入新映像，也不要用沒有 `--keep-data` 的 `write-usb.sh`：那會清空整支隨身碟，包括你的資料。

**使用 `amd-hx370` 的人，更新前多一步。** `gbos_efifb.ko` 是你自己放進工作目錄的檔案。請先 `git pull`，再照[升級說明](https://gitlab.com/aa22396584/googlebook-anywhere/-/blob/v0.3.8/docs/UPGRADE.md#不是-kano-的機型)重新建置它，然後才更新。放著舊檔時，建置會停下來，不會把它放進新的映像。

**更新隨身碟。** 在專案資料夾裡執行下面兩行。把 `generic-x86` 換成你的機型，`--work` 用當初建置的同一個工作目錄；當初設過的其他 `GBOS_` 設定也要一樣（`GBOS_GENERIC_KO` 除外）。沒寫 `GBOS_PROFILE` 時，建出來的是 `kano` 映像，更新會拒絕它。

```sh
git pull
GBOS_PROFILE=profiles/generic-x86 bash install/update.sh --work ~/gbos-generic --disk /dev/disk/by-id/usb-你的隨身碟
```

建置時就會出現許多 `PASS` 開頭的行，那只是映像的自我測試。之後可能要輸入你的密碼，還要輸入隨身碟的序號。最後一行是 `PASS: … updated …` 才算完成。如果隨身碟當初是用 Etcher 或 Rufus 寫的，最後一行可能是 `FAIL: sgdisk -v reports problems`，見[升級說明](https://gitlab.com/aa22396584/googlebook-anywhere/-/blob/v0.3.8/docs/UPGRADE.md#不是-kano-的機型)。

- Windows 的 WSL 通常看不到隨身碟。這時不要加 `--disk`，先只建置映像。再把映像檔和旁邊的 `.sha256` 檔帶到一台 Linux 電腦，在新版的專案資料夾裡執行 `sudo install/write-usb.sh --keep-data 映像檔 /dev/disk/by-id/usb-你的隨身碟`。
- 內建碟：說明文件裡的安裝碟只寫給 `kano`，而 `kano` 不需要這次修正。如果你用它把上面三種映像之一裝進了內建碟，請先 `git pull`，再用同一個工作目錄和同樣的 `GBOS_PROFILE` 執行 `bash install/update.sh`，但不加 `--disk`，這樣只會建置映像。再用新的映像重做安裝碟（那支隨身碟會被清空），從它的選單選保留資料的更新。這個做法沒有在這三種機型上試過。
- 不是用 git 下載的人，請改為下載新版，並沿用原本的工作目錄。

更新之後，開機選單上的「(previous version)」還是舊的映像，錯誤也還在。平常請用沒有這個字樣的項目。

更新之前請常存檔：凍結時只能按住電源鍵關機，還沒存檔的內容會不見。這樣關機等於突然斷電，所以之前幾分鐘內才存的檔案也可能遺失或損壞。

### 修好了什麼

v0.2.0 到 v0.3.7 的簡易畫面驅動程式（`gbos_efifb`）有一個錯誤。畫面靜止幾秒或螢幕關閉時，它會停掉每秒 60 次的計時器，並等計時器的工作結束。如果計時器剛好在同一刻於另一個處理器核心上觸發，兩邊會一直互相等待，整台電腦就停住：畫面、滑鼠、鍵盤和網路都沒有反應，也不會自己恢復。

現在驅動程式不再等待。它只做一個記號，計時器下一次觸發時看到記號，就自己結束。

另外修了同一個驅動程式的兩個小地方，和上面的凍結無關：驅動程式啟動失敗時，會先停掉計時器再釋放畫面記憶體；也不能再從系統裡手動把裝置和驅動程式分開。

### 測試狀態

- **這一版還沒有在實體電腦上安裝或更新過。** 這個錯誤也只在模擬的電腦上看過。
- 在模擬的電腦上，我們用一個讓計時器頻繁停止的設定比較了兩個版本：舊的驅動程式三次都凍結；新的驅動程式也跑了三次，每次將近一小時，都沒有凍結。用一般設定時，把螢幕關開 20 次，新的驅動程式也沒有凍結。
- 這些測試不能說明實體電腦會不會凍結，也不能說明多久一次。模擬的電腦無法從睡眠喚醒，所以螢幕是用指令關開的，從睡眠喚醒沒有測試過。
- 更新程式和 v0.3.7 相同。v0.3.7 寫的「更新仍有的限制」都還適用，見[以前的版本](https://gitlab.com/aa22396584/googlebook-anywhere/-/blob/v0.3.8/docs/RELEASE-HISTORY.md)。

> **Google 對映像的條款**。Google 的[下載頁面](https://developers.google.com/googlebook)寫著：“Recovery image files are provided solely for use on your personal or organization-managed Googlebook devices and may not be disassembled, decompiled, reverse engineered, modified, or redistributed except as expressly permitted by the license terms accompanying your device.”（我們的翻譯：復原映像檔（recovery image）僅供在你個人的、或由組織管理的 Googlebook 裝置上使用；除非裝置隨附的授權條款明文允許，否則不得反組譯、反編譯、進行逆向工程、修改或再散布。）同一頁還寫明，下載和使用這套軟體須遵守 [Google 服務條款](https://policies.google.com/terms)和 [Google 隱私權政策](https://policies.google.com/privacy)。本專案不含 Google 復原映像裡的任何檔案，也沒有取得 Google 的許可。請自行閱讀條款，並判斷你是否可以這樣使用這個映像。

## English

This release repairs one fault: with the images `generic-x86`, `rog-ally` and `amd-hx370`, the whole computer can suddenly freeze. It adds no new models and no new features.

**Who has to update.** If you use one of these three images, build the image again and update your system. The same goes for a model profile of your own that has `stack = "gop-swiftshader"`. `kano` does not use the faulty driver: for a `kano` system that is already on v0.3.7, nothing changes but the version number.

**Running `git pull` alone is not enough.** The fault is in the image, not in the updater, so it is only repaired once you have built the image again and updated the system.

**Back up first.** The update is designed to keep your data, but this version has not been updated on a real computer yet, so first copy important files to another place. Do not write the new image with Etcher or Rufus, or with `write-usb.sh` without `--keep-data`: that erases the whole stick, including your data.

**With `amd-hx370` there is one more step before the update.** You put `gbos_efifb.ko` into the work directory yourself. Run `git pull`, build that file again as the [upgrade guide](https://gitlab.com/aa22396584/googlebook-anywhere/-/blob/v0.3.8/docs/UPGRADE.en.md#models-other-than-kano) describes, and only then update. With the old file in place the build stops; it does not put that file into a new image.

**Update a USB disk.** Run these two lines in the project folder. Put your model in place of `generic-x86`, and use the same work directory as when you first built; set any other `GBOS_` settings that you used then as well (except `GBOS_GENERIC_KO`). Without `GBOS_PROFILE` a `kano` image is built, and the update refuses it.

```sh
git pull
GBOS_PROFILE=profiles/generic-x86 bash install/update.sh --work ~/gbos-generic --disk /dev/disk/by-id/usb-YOUR-STICK
```

Many lines that begin with `PASS` already appear during the build; they are only the self-test of the image. After that you may have to type your password, and you have to type the serial number of the stick. The update is complete when the last line says `PASS: … updated …`. If the stick was first written with Etcher or Rufus, the last line may be `FAIL: sgdisk -v reports problems`; see the [upgrade guide](https://gitlab.com/aa22396584/googlebook-anywhere/-/blob/v0.3.8/docs/UPGRADE.en.md#models-other-than-kano).

- WSL on Windows usually does not see the stick. In that case leave out `--disk`, so that only the image is built. Then take the image and the `.sha256` file next to it to a Linux computer, and run `sudo install/write-usb.sh --keep-data IMAGE /dev/disk/by-id/usb-YOUR-STICK` in the project folder of the new version.
- Internal disk: our guides describe the installer stick only for `kano`, which does not need this repair. If you used it to install one of the three images above, run `git pull` first, then `bash install/update.sh` with the same work directory and the same `GBOS_PROFILE`, but without `--disk`: then it only builds the image. Make the installer stick again with the new image (this erases that stick), and choose the update that keeps your data from its menu. This has not been tried on these three models.
- If you did not get the project with git, download the new version instead and go on using the same work directory.

After the update, the menu entry "(previous version)" is still the old image and still has the fault. Normally use the entry without these words.

Until you have updated, save often: when the computer freezes, holding the power button is the only way out. Anything not saved yet is lost. Turning the computer off this way is like a power cut, so files saved in the last few minutes can be missing or damaged as well.

### What was repaired

The simple screen driver (`gbos_efifb`) of v0.2.0 to v0.3.7 has a fault. When the picture has not changed for a few seconds, or when the screen turns off, it stops a timer that runs 60 times a second, and waits until the timer's work has ended. If that timer fires on another processor core at the same moment, the two wait for each other for ever, and the whole computer stops: the picture, the mouse, the keyboard and the network no longer react, and it does not recover by itself.

The driver no longer waits. It only sets a mark; the timer sees the mark the next time it fires, and ends by itself.

Two small places in the same driver are repaired as well. They have nothing to do with the freeze: when the driver fails to start, it now stops the timer before it gives the screen memory back; and the device can no longer be taken away from the driver by hand while the system runs.

### Test status

- **This version has not been installed or updated on a real computer yet.** The fault, too, has only been seen in an emulated PC.
- In an emulated PC we compared both versions with a setting that makes the timer stop very often: the old driver froze in all three runs, the new one in none of three runs of almost an hour each. With normal settings, the new driver did not freeze either when the display was turned off and on 20 times.
- These tests do not show whether, or how often, a real computer freezes. The emulated PC does not wake from sleep, so the display was turned off and on by a command, and waking from sleep has not been tested.
- The updater is the same as in v0.3.7. Everything under "Remaining limits of updates" in the notes of v0.3.7 still applies; see [earlier versions](https://gitlab.com/aa22396584/googlebook-anywhere/-/blob/v0.3.8/docs/RELEASE-HISTORY.md).

> **Google's terms for the image.** Google's [download page](https://developers.google.com/googlebook) says: "Recovery image files are provided solely for use on your personal or organization-managed Googlebook devices and may not be disassembled, decompiled, reverse engineered, modified, or redistributed except as expressly permitted by the license terms accompanying your device." The page also says that downloading and using the software is subject to the [Google Terms of Service](https://policies.google.com/terms) and the [Google Privacy Policy](https://policies.google.com/privacy). This project contains no file from Google's recovery image and has no permission from Google. Read the terms and decide for yourself whether you may use the image this way.
