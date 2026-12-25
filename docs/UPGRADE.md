# 升級（保留資料）

**繁體中文** | [English](UPGRADE.en.md)

裝好以後，新版本有兩種：

- **這個專案的新版本**，Google 的 build 不變，例如加了驅動、改了開機參數。
- **Google 的新 build**（新的 lapis recovery zip）。

兩種都用同一套更新方式：預期保留 `/data`（App、檔案、Google 帳號），不碰任何韌體；實際保留結果需自行確認。中途失敗時，原本的版本通常仍能開機。
例外是 ESP 放不下新舊兩份開機檔案：更新中途可能有一段時間，這顆碟自己的選單什麼都開不起來，例如新版換了核心的時候。從安裝碟更新內建碟，不必另外加選項；USB 碟要加 `--without-fallback` 才會更新。見下面「ESP 放不下兩個版本」。

## 怎麼知道有新版本

Google 的 OTA 簽章仍可能通過，但推測無法完成更新，且會與本專案更新工具爭用 slot。v0.3.0 映像在啟動時停止 `update_engine`；2026-10-29 KANO keep-data 更新至 16658739 後 uptime 65 分鐘時讀回 stopped，未證明全程不曾啟動；全新安裝的設定精靈／GMS 反應仍未驗證。Play 商店的 App 更新不受此限制。查詢新版請在建置用的電腦上執行：

```sh
install/check-updates.py [--json]   # --hint 只給 install.sh / update.sh 用；--json 與 --hint 不能並用
```

它只讀兩份公開的小 JSON，不下載映像、不帶 cookie 或 token，User-Agent 只有 `googlebook-anywhere-check-updates`，逾時 10 秒：

- **Google**：`https://dl.google.com/dl/edgedl/device/recovery/production_recovery.json`（`base/builds/16452207.sh` 註明的 recovery 索引），找 `target` 為 `lapis-user` 的項目，`buildidentifier` 開頭的 build 編號比釘選的（`GBOS_LAPIS_BUILD`，預設 16452207）新時，印出 `newer Google build available: <新> (pinned <舊>)`。新 build 要等這個專案加上 `base/builds/<build>.sh` 才能建置（見「支援 Google 的新 build」）。
- **這個專案**：GitLab Releases API（`https://gitlab.com/api/v4/projects/aa22396584%2Fgooglebook-anywhere/releases`，公開、不需 token），取 `upcoming_release` 不是 true 的最大 `vX.Y.Z` `tag_name`，和這份 checkout 的 [`docs/RELEASE-NOTES.md`](RELEASE-NOTES.md) 第 1 行比較。有新版時印出 `newer release available: <新> (this checkout <舊>)`，先 `git pull` 再更新。

兩份格式都在 2026-10-23 對照實際回應確認過。網路不通或格式不對時印出 `could not check`，結束碼仍是 0。

`update.sh` 開始建置前、`install.sh` 的最後摘要都會呼叫 `check-updates.py --hint`：只在有新版本時印一行 `NOTE (...)`，其他情況不印，也不會讓安裝或更新失敗。`--no-update-check` 或 `GBOS_NO_UPDATE_CHECK=1` 跳過（離線建置；這兩個只對直接執行的 `install.sh`／`update.sh` 有效，`docker-install.sh` 沒有轉發這個選項與環境變數）；設了 `CI` 時 `--hint` 不印任何東西。

## 原理：兩個 slot

映像本來就有 Android 的 A/B 結構：

- super 裡的動態分割區：`system_a`／`system_b`、`vendor_a`／`vendor_b`……；
- 實體分割區：`boot_a`／`boot_b`、`vbmeta_a`／`vbmeta_b`……。

發行的映像只填 slot a。`install/gbos-update.py` 把新版本寫進**預設不會開的那個 slot**，正在用的 slot 一個 byte 都不動：

1. super：新版本的動態分割區寫進空間（舊的那個 slot 的分割區讓出來），再改寫 LP metadata。正在用的 slot 的位置不變；寫入前先檢查，寫入後讀回比對。
2. 實體分割區：`boot`、`init_boot`、`vendor_boot`、`vbmeta`、`pvmfw`、`recovery`、`ota_recovery` 寫進目標 slot，每個都讀回比對。
3. ESP 上的開機檔案：
   - 目標 slot 的 initrd 是 `/gbos/<slot>/initrd.img`：新版本的 ramdisk 用 lz4 壓縮，加上它的 bootconfig。bootconfig 裡的 `androidboot.slot_suffix` 改成這個 slot，`boot_part_uuid` 改成這顆碟的 boot_a。
   - kernel 一樣就共用，不一樣才另放 `/gbos/<slot>/kernel.efi`。
4. 開機選單：
   - `lapis-quiet.conf` 等選項改指向新的 slot；
   - 原本的選項改名為 `prev-*.conf`，標題後面加「(previous version)」；
   - ESP 放得下兩個版本時才保留；Google build 相同時 kernel 共用，放得下；
   - 更新前就能知道會不會保留：`sudo python3 install/gbos-update.py plan <碟> --image <映像>` 不寫任何東西，會印出
     `previous version kept on this disk's boot menu: yes` 或 `NO (原因)`。
   - 不屬於 Googlebook 的開機項目會留著，見「[你自己加的開機項目](#你自己加的開機項目)」。

寫入的順序（每一步都會印出來）：（開機分割區有損壞時：先修好，見「中途停下來」）→ state 檔 →（從安裝碟更新內建碟時：先處理隨身碟選單，見下面）→ 刪掉目標 slot 舊的選項與檔案
→ 動態分割區 → 實體分割區 → LP metadata → 新的開機檔案 →（安裝碟：隨身碟選單改開新版本）→ 切換開機選單 → 刪掉 state 檔。
在切換之前，沒有任何選單項目會開正在寫的那個 slot。

永遠不寫：

- userdata、metadata、misc、frp_persist、desktop_security_persist、desktop_security_storage；
- 分割表；
- 其他所有分割區。

工具內有寫入防護：寫到這些範圍會在寫之前失敗。

開始寫之前，以下情況會拒絕，一個 byte 都不寫：

- 碟上的 AVB 金鑰和新版本不同（會讓 KeyMint 的金鑰、螢幕鎖失效）；
- 機型不同；
- KeyMint／Gatekeeper 的選擇不同；
- Google build 比碟上的舊（v0.3.6 以前（含），更新中斷之後不一定擋得下，見下面）；
- 分割表不同（需要全新安裝）；
- 新版本多了動態分割區（需要全新安裝）；
- super 放不下，或超過 super 裡這個 slot 的群組上限；
- 映像和它的 `.sha256` 不符；
- 「[你自己加的開機項目](#你自己加的開機項目)」裡的三種情況；
- ESP（或安裝碟的 XBOOTLDR）的 FAT 標示的大小超過它的分割區（mtools 會寫到下一個分割區）；
- 打開的裝置和確認過的不同：major:minor（`--rdev`），以及 `write-usb.sh` 另外傳的 sysfs 路徑（`--syspath`）與容量（`--bytes`）。

更新中斷後，先執行 `sudo python3 -I install/gbos-update.py inspect <磁碟>`，或在安裝碟的更新畫面輸入序號前，查看 `update in progress`。

- 顯示 `a` 或 `b` 時，ESP 上的 `/gbos/update-state.txt` 記著要更新的 slot。請用同一份映像和原來的方式繼續更新。
- 共用來源更新若顯示 `late menu phase`，代表無法確認 `lapis-quiet.conf` 和 `lapis-debug.conf` 都還指向原來的 slot。即使來源相同也請勿重跑。請保留進度檔，核對選單和已安裝的版本。
- 顯示 `no` 時，選單可能已切換到新版本。先核對預設 slot 和版本，直接重跑可能覆寫上一版。回復上一版（`rollback`）失敗時也要先核對選單。
- 顯示 `unknown` 時，進度檔已損壞。先查看下方的修復說明及 `plan` 的結果。若檢查失敗，請保留資料並排除錯誤，全新寫入會清除整顆碟。

確認更新尚未完成後，請留意以下情況。

- ESP 只放得下一個版本時，斷電後可能哪個版本都開不起來。放得下兩個版本時，模擬的 28,723 個斷電點裡沒有一個讓這顆碟自己的選單變成這樣
  （40 種磁碟，整個磁區沒寫進去，不包括寫壞的磁區）。萬一開不起來：
  內建碟：在安裝碟上再選一次「Update Googlebook on the internal disk」；USB 碟：在寫它的那台電腦上把同一個更新再跑一次。
  更新會寫完，這顆碟就能再開機；
- 再跑一次同一個更新，會從那個 slot 重新寫完。若這顆碟自己的選單已經有選項換成新版本，就只補完選單，不重寫；
- 這顆碟自己的選單已經換成新版本後才停下、接著跑的是另一個版本：正在用的新 slot 不動，寫進比較舊的那個；
- 只要新版本可能已經開過機，比「停下的那個更新」還舊的 Google build 就會被拒絕，因為 /data 可能已經升級過。有安裝碟時，安裝碟的選單會比
  這顆碟自己的早一步換成新版本，從那一刻起就會拒絕。如果停下的那次更新是 v0.3.6 或更早的更新程式做的，
  它沒有留下這一刻的紀錄；進度檔壞了或不見了時，也看不出來。這兩種情況下，只要新版本的 initrd 已經寫到這顆碟上，就會拒絕；
  把同一個更新再跑一次即可。如果停下之後，`/gbos`、`/gbos/a` 或 `/gbos/b` 資料夾，或其中的 `release.txt` 檔被刪掉或改了名字，
  更新程式就看不出這一點；
- `rollback` 會拒絕，要先把更新跑完。

**確認仍有更新進行中時，請先完成同一個更新，再安裝別的版本。** 手邊沒有那一版時，用比它新的版本，不要用較舊的：新系統可能已經升級過你的資料，
換回舊系統後可能無法啟動。v0.3.6 以前（含）的更新程式，在更新中斷之後不一定會擋下較舊的 Google build。從 v0.3.7 起會擋下，
由舊版更新程式做到一半的更新也一樣，但還有一個例外：上面說的資料夾或 `release.txt` 不見了或改了名字。開機分割區損壞也可能造成這種情形，
在測試裡只發生在「只有安裝碟的選單能啟動新版本」的時候。

斷電也可能打斷開機分割區（ESP）自己的目錄表（FAT）或 state 檔的寫入，只寫了一半。下一次更新會自己處理：

- 先在一份複本上算出怎麼修、用修好的複本做完所有檢查；會拒絕的話，碟上一個 byte 都不改。確定要更新了才寫回去。
- 只會丟掉更新自己會重寫的檔案（`/gbos/`、`/loader/entries/`、`/loader/loader.conf`、`/kernel.efi`、`/initrd.img`）裡已經壞掉的。
  其他檔案或資料夾壞了（例如 `/EFI`）就拒絕，不猜。
- 開機分割區有損壞、而且第一個磁區和它自己的備份對「大小、配置」說法不同時也拒絕：大小看錯，好的檔案會被當成壞的。
  這時系統通常還開得起來，但不能更新；要在另一台 Linux 上用 `fsck.fat` 檢查那個分割區，或重新安裝（資料會不見，先備份）。
  磁碟名稱不同、「上次沒有正常卸載」這類沒有人會用到的差異，只列出來，不去動它。
- 開機分割區壞過、state 檔壞了、或預設項目不見時，不能只看選單決定「正在用的是哪個 slot」：工具會把那個 slot 的內容整個讀一遍，
  和它自己的 vbmeta 裡的雜湊比對（約 4 GB）。兩個 slot 都無法證明完整時就拒絕。
- 較新的那個 slot 壞了、只剩上一版完整時，預設會先換成上一版，更新照樣可以做。但較新的版本可能已經升級過 /data，所以比它舊的
  Google build 一律拒絕，中途停下後再跑也一樣。`plan`、`inspect` 和中途停下的訊息都會寫出兩個 build 編號；在更新完成之前，上一版不一定能用這份
  /data 開機。那個 slot 的 build 編號完全讀不到時（更新紀錄、ramdisk、vbmeta 都壞了）也會拒絕；確定手上的版本沒有比較舊，再加
  `--rdev MAJ:MIN` 和 `--allow-build-change` 直接執行 `gbos-update.py apply`（`lsblk -dno MAJ:MIN,SIZE,SERIAL <碟>` 會列出這兩個數字，也看得出是哪顆碟）。如果判斷錯了，舊版本可能無法用這份 /data 開機，就只能全新安裝，資料會不見。
- `gbos-update.py inspect <碟>` 與 `plan` 會用一般文字列出哪裡壞了、修理時會丟掉什麼，不寫任何東西。
- 安裝碟自己的開機分割區壞了：同一次更新會先用同樣的方式修好它，再繼續。只會丟掉更新自己寫進去的東西
  （`/gbos-nvme/` 與 `/loader/entries/gbos-nvme*.conf`），接著重新寫好。安裝碟自己的檔案或選項
  （維護系統、「Update Googlebook on the internal disk」）壞了、不見了，或 `/loader/entries/` 裡有看不出是誰的殘留，就拒絕：用另一台 Linux 的 `fsck.fat` 檢查，或重寫安裝碟，再跑一次更新。
- 內建碟和這支安裝碟上都沒有「更新前那個版本」的開機檔案時會拒絕，並說明缺的是哪個 slot。更新停下時用的若是另一支安裝碟，請改用那一支。
  沒有的話，就從另一台 Linux（或 Linux 隨身碟）把更新做完，不經過安裝碟：
  `sudo python3 install/gbos-update.py apply /dev/<內建碟> --rdev MAJ:MIN --image <新映像> --mode nvme --without-fallback`。
  `lsblk -dno MAJ:MIN,SIZE,SERIAL /dev/<內建碟>` 會列出這兩個數字，也看得出是哪顆碟。資料會保留，做完這顆碟就能自己開機。

這部分只在合成的小磁碟映像上測過（在任一次寫入處切斷電源、隨機損壞），還沒有在實機上斷電測試；不處理會謊報「已寫入」的磁碟與壞軌。

## 你自己加的開機項目

**從 v0.3.7 起，更新不會刪掉不屬於 Googlebook 的開機項目。** 你，或你另外安裝的系統，在 Googlebook 的開機分割區（ESP）加過的項目，以及它們啟動的檔案，都原封不動。`plan` 和更新時會列出它們的名字。

**看的是更新程式的版本，不是已安裝系統的版本。** v0.2.0 到 v0.3.6 的更新程式會刪掉這些項目，事先不會提醒，通常連它們啟動的核心（kernel）和 initramfs 也一起刪掉。所以每次更新前先 `git pull`；更新內建碟之前，用目前的版本重做安裝碟。以前已經被刪掉的項目，更新救不回來：請從你的備份放回去，或用另一套系統自己的工具重新建立。

那裡沒有另外加過項目的人，不用做任何事；我們的安裝程式不會加這種項目。全新安裝不一樣，它會清掉整個磁碟。如果 Googlebook 那顆碟上有不是我們的分割區，例如另一套 Linux 的，更新在寫入任何東西之前就會拒絕，並說需要全新安裝；想保留另一套系統就不要這樣做。除了安裝碟，更新不會寫入別的磁碟。

### 更新之前

加過項目的話，建議先備份，並記下 `loader.conf` 裡 `default` 或 `preferred` 那一行。你需要一套 Linux，以及一個放備份的地方：重新開機後還在，而且不靠另一套系統的開機項目也讀得到，例如另一支隨身碟。用 `lsblk -o NAME,SIZE,TRAN,MODEL,PARTLABEL` 找到 Googlebook 那顆碟的 `EFI-SYSTEM`，把 `/dev/sdX1` 換成它；安裝碟上也有一個 `EFI-SYSTEM`，不要弄錯。

```sh
sudo mount /dev/sdX1 /mnt
ls /mnt/loader/entries        # 一定要看到 lapis-quiet.conf，沒有就是找錯分割區
cat /mnt/loader/loader.conf   # 記下 default 或 preferred 那一行
mkdir ~/googlebook-boot-copy-1 && cp -r /mnt/. ~/googlebook-boot-copy-1/
diff -r /mnt ~/googlebook-boot-copy-1 && echo saved
sudo umount /mnt              # 還掛載著的時候，更新會拒絕
```

### 更新停下來的時候

有三種情況，更新會在寫入任何東西之前停下，並寫出原因和做法：

| 原因 | 做法 |
|---|---|
| 開機選單的預設項目不是我們的 | 照訊息把 `loader.conf` 的那一行改成 `default lapis-quiet.conf`，更新完再改回來。如果那是複製我們的項目改成的，先從新的 `lapis-quiet.conf` 重做一份，再設成預設 |
| 你的項目會啟動這次更新要換掉的檔案或版本 | 照打它印出的指令，把項目存起來、從選單拿掉，再跑一次更新。之後從新的 `lapis-quiet.conf` 重做一份 |
| 你的項目用了我們的名字，例如 `lapis-quiet+3.conf` | 照打它印出的指令，再跑一次更新。之後用自己的名字放回去 |

**更新內建碟時**，這段訊息出現在安裝碟的畫面上，那裡沒有命令列。先把畫面拍下來，再按 Enter，電腦會關機。接著在那台電腦上，用另一支隨身碟啟動一套 Linux，在那裡做。先用 `lsblk -o NAME,SIZE,MODEL,PARTLABEL` 核對分割區，名稱可能和訊息裡的不同（內建碟的是 `EFI-SYSTEM`，安裝碟選單的是 `XBOOTLDR`）。做完再從安裝碟更新一次。

我們的名字只有 `lapis-quiet.conf`、`lapis-debug.conf`、`lapis.conf`，以及這三個前面加上 `prev-` 的。`+3` 這種開機計數不算在名字裡，systemd-boot 也是這樣比對的。它印出的指令會把項目存在同一個分割區的最上層，檔名後面加 `.saved`。

### 更新之後放回去

只做你需要的那幾行，檔名換成你的。不要把整個備份蓋回去：用舊檔案蓋掉新檔案，Googlebook 可能會開不起來。

```sh
sudo mount /dev/sdX1 /mnt
sudo nano /mnt/loader/loader.conf       # 預設項目：改回你記下的那一行
sudo mv /mnt/lapis-quiet+3.conf.saved /mnt/loader/entries/my-linux.conf     # 名字像我們的項目：用自己的名字放回去
sudo cp -n ~/googlebook-boot-copy-1/loader/entries/arch.conf /mnt/loader/entries/   # 不見的項目：從備份放回去
sudo umount /mnt
```

從備份放回項目時，它的 `linux`、`initrd` 那幾行寫的檔案如果也不見了，要先放回原來的資料夾，例如 `sudo cp -n ~/googlebook-boot-copy-1/vmlinuz-linux /mnt/`。`cp -n` 不會覆蓋已經存在的檔案。預設項目改回你自己的之後，下一次更新會再停下來一次，照同樣的方法做就好。

### 改過我們的項目，或複製一份來改

- **直接改在我們的項目裡**：每次更新都會重寫。想保留就複製一份，取自己的名字，例如 `nosound.conf`。
- **複製一份改成的**：更新會留著它。更新之後，它啟動的是上一個版本；如果這次換了比較新的 Google 組建，它可能不能再用你的資料開機。再下一次更新要換掉那個版本，所以會停下，直到你拿掉這份複本。更新完成後，請從新的 `lapis-quiet.conf` 重新複製再改，不要放回舊的。
- 開機分割區只放得下一個版本時，第一次更新通常就會因為這種複本停下，之後換核心的更新也幾乎每次都會。
- 安裝碟上如果有「Googlebook (internal disk)」項目的複本，每次更新都會停下；請從新的 `gbos-nvme.conf` 重做。

### 預設項目，以及開機分割區損壞的時候

- 更新只改 `loader.conf` 裡的預設項目那一行，其他你加的行會留著。內容和我們某一版寫的完全一樣時，整個檔案會換成新版的。這裡說的是被更新的那顆碟。更新內建碟之後，安裝碟自己的 `loader.conf` 會整個重寫。
- 有兩種情況，預設項目是你的也不會停下：上一次更新沒有做完，或開機分割區壞掉、遺失了東西。這時更新會繼續，把預設改成我們的，並在最後印出你原來那一行，讓你放回去。如果又在寫完 `loader.conf` 之後斷電，那一行就不會再印出來，所以更新前先記下來。
- 開機分割區損壞時，修理會丟掉 `/loader/entries/` 裡本身已經壞掉的項目檔，你的也一樣；`plan` 會先列出來。沒有壞的不受影響。
- 在開機選單上按 `d` 設的預設項目，存在電腦的韌體裡，比 `loader.conf` 優先，更新程式看不到。對「(previous version)」按過 `d` 的話，更新後啟動的仍是「(previous version)」，但那已經是另一個版本：更新前最新的那一個；你原本在用的那個已經被換掉。更新前請到最新的項目上再按一次 `d`。如果是因為最新的版本不能用，才改用上一個版本，請先執行 `rollback`，再對沒有「(previous version)」的項目按 `d`，然後才更新。

### 測過什麼

以上在合成的小磁碟映像上測過，也在虛擬機裡用真正的 systemd-boot 啟動過：更新兩次之後，另一套系統的項目仍然啟動原來的核心。還沒有在實體電腦上試過。

## 隨身碟使用者（Linux／WSL）

用**當初建置的同一個工作目錄**，裡面有你的 AVB 金鑰。這個指令是給 KANO 的，其他機型見[下面](#不是-kano-的機型)：

```sh
git pull
bash install/update.sh --work ~/gbos-work --disk /dev/disk/by-id/usb-<你的隨身碟>
```

`update.sh` 依序做兩件事：

1. `install.sh --update`：
   - 原始碼變了，舊的 base 或映像就移到 `base.prev`／`build.prev`；
   - 如果重建中斷，重試時會保留已有的 `.prev`，將未完成的目錄移到 `base.incomplete` 或 `build.incomplete`。若同名目錄已存在，請先查看紀錄並把該目錄移到別處，再重試。
   - 用保存在 `~/gbos-work/keys/vbmeta.pem` 的 AVB 金鑰與 `~/gbos-work/keys/apex-keys/` 的 APEX payload／container keyset 重建。AVB 金鑰旁的 `apex-keys/` 目錄是簽章身分的一部分；請和 AVB 金鑰放在一起、一起備份，每次更新都用同一對建置。若 `GBOS_AVB_KEY` 指到暫存目錄裡的複本，預設 keyset 目錄會跟著變、每次建置都會產生全新的 APEX keyset；請把 `GBOS_APEX_KEYS_DIR` 指到固定的持久目錄。v0.1.0 的工作目錄第一次執行時，會從 `base/keys/` 複製 AVB 金鑰；APEX keyset 則由首次啟用 IFMA 修補的建置建立並持續沿用。
2. `sudo install/write-usb.sh --keep-data <映像> <隨身碟>`：
   - 和全新寫入一樣的防呆：只接受 USB 整顆碟、不能是系統碟或使用中、要輸入序號；
   - 然後交給 `gbos-update.py`。

> **不要刪 `~/gbos-work/keys/`，也不要只備份 `vbmeta.pem` 而漏掉 `apex-keys/`**。遺失其中任何一組都會改變映像身分。`out/build-info.txt` 記下兩個 APEX 指紋（payload 公鑰 SPKI 與 container 憑證的 SHA-256）；更新前後比對，必須維持相同指紋。第一次從 Google 簽章的 APEX 更新到自行重簽的 APEX 尚未在 KANO 實機驗證；更新前應保存資料並記錄 build-info 中的兩個 APEX 指紋，後續建置必須維持相同指紋。若身分不連續，請停止 keep-data 更新並改做全新安裝。

### 不是 KANO 的機型

沒有指定機型時，`update.sh` 建出來的是 `kano` 映像。更新會因為機型不符而拒絕它，隨身碟不會被改動，但新版本也沒有裝進去。
使用 `amd-hx370` 的人，請先做這一節最後面的步驟，再執行這裡的指令。
`generic-x86`、`rog-ally`、`amd-hx370` 和自己做的機型，要加上當初建置時用的 `GBOS_PROFILE`；工作目錄和其他設過的 `GBOS_` 設定也要和當初一樣（`GBOS_GENERIC_KO` 除外）：

```sh
git pull
GBOS_PROFILE=profiles/generic-x86 bash install/update.sh --work ~/gbos-generic --disk /dev/disk/by-id/usb-<你的隨身碟>
```

執行前先確認機型。每次用不同的設定或原始碼重建，舊的映像會移到 `build.prev`，而原本在 `build.prev` 的那一份會刪掉。

如果隨身碟當初是用 Etcher 或 Rufus 寫的，最後可能出現 `FAIL: sgdisk -v reports problems`。這時新版本已經寫好，資料也還在，只是備份分割表不在隨身碟的最後面。

`amd-hx370` 的 `gbos_efifb.ko` 是你自己放進工作目錄的檔案。新版本改了這個驅動程式時（例如 v0.3.8），`git pull` 之後、更新之前，先在 x86-64 的 Linux 上重新建置它。
`W` 是你的工作目錄，`efifb-new` 必須是還不存在的資料夾；需要 `mtools`、`lz4` 和 `xz`。放著舊檔時，建置會停下來：

```sh
W=~/gbos-work
python3 builder/kmod/prepare.py "$W/base/kano-real.img" "$W/base/cache/otatools" "$W/efifb-new"
bash builder/kmod/build-gbos_efifb.sh "$W/efifb-new/kh" "$W/efifb-new/symvers.txt" \
    "$W/inputs/generic/gbos_efifb.ko" "$W/inputs/kmod-toolchain"
```

### ESP 放不下兩個版本

Google 新 build 換了 kernel 時就是這種情況：KANO 的 ESP 是 64 MiB，kernel 約 27 MB，兩個版本的 kernel 加 initrd 放不下。
工具會拒絕並說明。這時加 `--without-fallback` 再執行一次，開機選單只剩新版本，而且順序是先刪舊檔案、再寫新檔案：

- **從刪掉舊檔案到切換選單之前，這顆碟自己的開機選單哪個版本都開不了**。工具停在這段期間時會明說（包括重跑時又停下）；
  請先依上面的步驟檢查更新進度，確認後再用同一份映像繼續。
- 只有新的開機檔案還放得進舊檔案旁邊、只差兩個 previous-version 選項的幾 KiB 時，才會先寫新檔案、切換之後再刪舊檔案；
  實際上幾乎不會遇到。

想退回時，用舊的映像再跑一次 `write-usb.sh --keep-data`。舊映像在 `~/gbos-work/build.prev/`。

## 內建碟使用者（安裝碟）

內建碟上的 Googlebook 要用安裝碟更新，不是 `write-usb.sh --keep-data`（那個指令會拒絕多了 XBOOTLDR 與 kano-maint 的碟）。2026-10-29 已在 KANO 由 16452207 slot a keep-data 更新至 16658739 slot b；套件清單、帳號數、設定、鎖定狀態及主要使用者檔名比對相同，個人檔案內容、逐項 App 資料／登入有效性未驗證，見 [驗收紀錄](VERIFICATION-v0.3.0.md)；先備份並保留原有 AVB 與 APEX 簽章身分，確認後再執行：

1. 在自己的電腦建出新映像。用**同一個**映像跑 `install/stick/make-pristine.py`，再跑 `install/make-installer-stick.sh`（`--root` 與 `--xbootldr` 見 `install/stick/README.md`）。維護系統會寫進新的安裝碟檔，不必在隨身碟上再跑 `setup-stick.sh`。
2. `sudo install/write-usb.sh <安裝碟檔> /dev/disk/by-id/usb-<你的隨身碟>`。不要加 `--keep-data`。
3. 從隨身碟選單選「Update Googlebook on the internal disk (keep data)」。

手上已經有一支維護系統隨身碟、只想換其中的 Googlebook 分割區時，開發者仍可用 git repo 裡的 `tools/harness/kano-delta-push.py`（發行包沒有這個工具），然後重做 pristine 與選單。那不是上面這條一般流程。

這個選項和安裝程式用同一套開機防護：

- lockdown、`efi=noruntime`；
- 完整的 module_blacklist、built-in 驅動的 initcall 封鎖。

執行時：

1. 先顯示內建碟目前的版本與 slot；
2. 要你輸入序號最後 4 碼；
3. 核對隨身碟上的新版本（super 的 SHA-256 等），再寫入另一個 slot。

隨身碟選單也會跟著更新：

- 寫入任何 slot 之前：隨身碟上的「Googlebook (internal disk)」與「Googlebook (internal disk, previous version)」都改開
  正在用的版本，用的是隨身碟上的複本（`/gbos-nvme/<slot>/`，從內建碟本身複製；隨身碟原本的複本可能比較舊，例如內建碟
  曾用另一支安裝碟更新過）。指向目標 slot 的項目與檔案先刪掉；
- 新 slot 寫完、讀回比對之後：「Googlebook (internal disk)」改開新版本，「(previous version)」開原本的版本；
- 中途停下時，再進入更新畫面，依上面的 `update in progress` 判斷是否能重試。尚未確認前，按 Enter 取消；
- 更新完成後，隨身碟選單的預設設成「Googlebook (internal disk)」。

內建碟的 ESP 放不下兩個版本時，從安裝碟更新不需要 `--without-fallback`。新的開機檔案放不進舊檔案旁邊時（通常是 Google 換了 kernel 的新 build），會先刪舊檔案：從那時到切換選單之前，內建碟自己的選單開不了任何版本，只能從這支安裝碟的
「Googlebook (internal disk)」開機。

有兩支安裝碟時：用其中一支更新過內建碟之後，另一支上的「Googlebook (internal disk)」與「(previous version)」還是舊的
複本，開了會用舊的 kernel／initrd 開已經換過的 slot。不要直接開那支安裝碟上的這兩個選項；先用它跑一次更新（或
`rollback --stick-boot`，它會拒絕不一致的複本），讓它重新同步。

## 退回上一版

2026-10-29 的失敗候選曾兩次退回舊版並保留資料；成功更新至 16658739 後再退回仍未驗證。新版可能已升級 `/data`，保留 previous-version 選項不保證舊版可開機。

- **開機選單**：選「Googlebook KANO quiet (previous version)」，就是更新前的那個 slot，用的是同一份 /data。
- **改成預設**：`gbos-update.py rollback <碟> [--rdev MAJ:MIN] [--stick-boot <安裝碟的 XBOOTLDR>] [--allow-build-change]`
  （需要 root，碟上的系統不能在執行中）。它把「目前」與「previous version」兩組選項互換，什麼分割區都不寫。之後的更新會寫進換下來的那個 slot。
  - block device 一定要給 `--rdev`：先用 `lsblk -dno MAJ:MIN <碟>` 確認是哪顆碟；
  - `--stick-boot`：安裝碟上的「Googlebook (internal disk)」與「(previous version)」也跟著互換；隨身碟的複本不是這顆碟的開機檔案時（例如之後用別支安裝碟更新過）會拒絕；
  - 更新做到一半時拒絕（要先跑完）；上一版不完整、或目前版本少了一個必要的開機選項時也拒絕（那樣就換不回來了）。
- **Google build 不同時**：新版本開過一次以後，Android 已經把 /data 升級了。舊版本不一定能用這份 /data 開機（Android 不支援降級）。只在新版本完全開不起來（還沒碰過 /data）時，退回才可靠；否則只能全新安裝。更新時畫面會提醒這一點，`rollback` 也會拒絕，除非加 `--allow-build-change`。

## 支援 Google 的新 build（維護者）

每個 Google build 的釘選值在 `base/builds/<build>.sh`：

- recovery zip 的網址與 SHA-256；
- 裡面映像的 SHA-256 與大小；
- 每個中間產物的 SHA-256；
- vendor／system_ext 分割區大小。

`base/build-base.sh` 與 `install/install.sh` 讀 `GBOS_LAPIS_BUILD`（預設 16452207）選擇其中一個。

本樹也提供 16658739（CL3B.260622.276.R4）的獨立 pins。選它時，整個 base 與裝置建置都要使用相同的
`GBOS_LAPIS_BUILD=16658739`，例如：

```sh
GBOS_LAPIS_BUILD=16658739 GBOS_APEX_KEYS_DIR=/path/to/existing/keys/apex-keys \
  install/install.sh --work /path/to/work --key /path/to/existing/keys/vbmeta.pem --update
```

AVB 與 APEX 金鑰必須沿用既有安裝的身分。切換 Google build 會使 base 快取失效，即使 base 原始碼沒有改變；
`--update` 會保存上一份 base，再依選定的 pins 重建。16658739 保留相同 kernel／開機參數；AVB rollback index
從 1339 更新到 stock 的 1369，分割區 UUID、fingerprint、security patch 與 APEX salts 從該 build 的原始映像核對。
KANO 的這次 keep-data 更新已有上述有限實機證據；其他機器仍須按上述跨 Google build 的驗證步驟進行，不能以軟體建置或 QEMU 取代。

實驗性螢幕亮起修正另須明確設定 `GBOS_EC=drain`；只選 16658739 不會啟用 drain。它不能和其他 EC 功能並用，休眠失敗恢復可能重設 AP 並丟失資料。先決條件見 [安全說明](SAFETY.md)，實機結果見 [v0.3.0 驗收紀錄](VERIFICATION-v0.3.0.md)。

新增一個 build 的步驟：

1. 從 Google 的 recovery 索引（`production_recovery.json`）取得新 zip 的網址與 SHA-256，複製一份 `base/builds/16452207.sh` 改名。
2. 用 `build-base.sh --allow-drift` 跑一次。
   - 看每個 WARNING：哪個中間產物變了、為什麼變（kernel、ramdisk、分割區大小）。
   - 確認沒問題後，把新的 SHA-256 填進新檔。
   - 分割表若和舊 build 不同，現有安裝無法 A/B 更新，`gbos-update.py` 會拒絕並要求全新安裝。這件事要寫進發行說明。
   - `builder/image.py` 用 SHA-256 釘住 build 16452207 的 vendor_boot 開機參數，`tests/builder/profile-test.py` 的 `VCMD` 也是
     這份參數。新 build 的參數不同時，建置會在這裡停下（fail closed）：逐項確認差異（特別是 console、SPI、看門狗相關的參數，
     以及 `_safety.toml` 的 `stock_drop` 是否還涵蓋），再更新這兩處。
3. 跑完整測試：
   - `tests/builder/e2e.sh`（新使用者流程與 QEMU 自我測試）；
   - `python3 tests/update/qemu-update.py <空目錄> <上一版映像> <新映像>`：舊版開機 → 更新 → 新 slot 開機、/data 同一個檔案系統 → previous version 開機；
   - 實機：先在隨身碟驗證，再更新內建碟。
4. 確認 KeyMint／Gatekeeper 的選擇（bootconfig 的 `androidboot.vendor.apex.*`）沒變。變了的話，更新會被拒絕：換 KeyMint 會讓已安裝系統的金鑰與螢幕鎖失效，要另外設計遷移。

## 測試

- `python3 tests/update/selftest.py <空目錄>`：小型合成碟，不需要 root 或 QEMU。涵蓋：
  - 更新、第二次更新（換 kernel）、退回（含跨 Google build、安裝碟選單一起互換）；
  - 每一種拒絕（碟不變）；
  - 每一步中斷後重跑；內建碟的第二次更新在每一步中斷時，兩邊的選單都沒有項目開正在寫的 slot；
  - 內建碟模式與安裝碟選單（含兩支安裝碟輪流更新）；
  - ESP 放不下時的兩種順序與中間的視窗；
  - 寫入防護。
- `tests/update/fat-check-test.py`：損壞的開機分割區，和 mtools、`fsck.fat` 的讀法比對；`tests/update/cuts.py`（selftest 的一段）：在更新的任一次寫入處
  切斷電源，下一次更新都必須把碟修好，結果和沒斷電時相同。
- `tests/update/check-updates-test.py`：`check-updates.py` 與 `update.sh` 提示的離線測試（`tests/update/fixtures/updcheck/` 是兩份公開 JSON 的精簡複本，加上較新／較舊的項目；網路錯誤與逾時用本機 socket）。`GBOS_UPDCHECK_LIVE=1` 時多一項讀真正的兩個網址，預設跳過。`install.sh` 摘要裡的提示在 `tests/install/install-sh-test.sh` 測。
- `tests/update/power_loss.py`（selftest 的一部分）：記住 ESP 在上一次 flush 時的內容，每次變更前檢查是否仍有版本能開機，在每一次 flush 之前模擬斷電，再從那個狀態把更新跑完。
- `tests/update/mutate.py`：把 `gbos-update.py` 列出的防護與每一次 flush 逐一在暫存複本裡拿掉，每一項都必須讓 selftest 或 `fat-check-test.py` 至少一項檢查失敗（改壞後無法編譯、或 selftest 沒有任何一項失敗就崩潰，都算這個清單的錯誤）。不在清單上的：只在寫入程式本身出錯時才會觸發的事後檢查，以及要真的 block device 才能測的 sysfs 路徑檢查（`tests/install/run.sh` 用 loop 裝置測）。
- `python3 tests/update/qemu-update.py <空目錄> <N> <N+1>`：真的映像，Linux＋KVM。依序：
  1. N 第一次開機（/data 格式化）；
  2. 更新；
  3. 韌體 → ESP → systemd-boot 開預設（slot b）；
  4. slot b 的 serial-debug 開機：掛載的是 `system_b` 等、/data 沒有重新格式化、f2fs UUID 不變；
  5. previous version（slot a）開機：同上；
  6. 在 systemd-boot 選單用按鍵選「(previous version)」。
