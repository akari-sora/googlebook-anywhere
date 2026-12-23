# Googlebook Anywhere v0.3.6

<!-- release-status: released -->

## 中文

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
