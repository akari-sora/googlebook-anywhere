# Mac 模組：在 Mac 的視窗裡執行 Googlebook OS

[English](README.md) · **繁體中文** · [简体中文](README.zh-CN.md) · [日本語](README.ja.md)

用你下載的 recovery 檔案，在 Apple 晶片 Mac 的虛擬機裡執行 Google 官方的 Googlebook OS（arm64 版）。這是 [Googlebook Anywhere](../README.zh-TW.md) 的一部分。

![虛擬機裡的 Googlebook OS 桌面，開著「設定」和「檔案」，沒有登入任何帳號](../showcase/module-mac.webp)

> 這不是 Google 的官方專案。repo 裡沒有 Google 復原映像裡的任何檔案：系統從 Google 的伺服器直接下載到你的電腦。
>
> **Google 對映像的條款**。Google 的[下載頁面](https://developers.google.com/googlebook)寫著：“Recovery image files are provided solely for use on your personal or organization-managed Googlebook devices and may not be disassembled, decompiled, reverse engineered, modified, or redistributed except as expressly permitted by the license terms accompanying your device.”（我們的翻譯：recovery 映像檔僅供在你個人的、或由組織管理的 Googlebook 裝置上使用；除非裝置隨附的授權條款明文允許，否則不得反組譯、反編譯、進行逆向工程、修改或再散布。）同一頁還寫明，下載和使用這套軟體須遵守 [Google 服務條款](https://policies.google.com/terms)和 [Google 隱私權政策](https://policies.google.com/privacy)。本專案不含 Google 復原映像裡的任何檔案，也沒有取得 Google 的許可。請自行閱讀條款，並判斷你是否可以這樣使用這個映像。

**這個模組建立在 Skylar Taylor-Barrick 的 [gbos-vm](https://github.com/skylartaylor/gbos-vm) 之上**。那是一個獨立的專案，在這個模組出現之前就已經能在 Mac 上執行 Googlebook OS。這裡用了它的映像建置工具、繪圖路徑和 App 的基礎。我們做的是：更快的啟動、關閉視窗後讓虛擬機待命、支援目前的 recovery 版本，以及不需要 Homebrew、每個下載都會核對的建置流程。

## 快速開始

需要準備：

- 一台 Apple 晶片的 Mac。我們用 24 GB 記憶體的機器執行；虛擬機預設占 4 GB。
- macOS 14 以上。**以 macOS 14 以上為目標建置，但目前只在 macOS 27.0（M6）上使用過。** 在 M5 Ultra（macOS 27.2.1）上只啟動過一次，用來測試網路。 我們的程式用到的元件最高只要求 macOS 14。UTM.app 另外帶有一個給 Windows 遊戲用的程式庫（D3DMetal），要求 15.4；在我們檢查的那次執行中沒有載入它。
- Apple 的 Command Line Tools：`xcode-select --install`。不需要 Homebrew，也不用 sudo。
- 約 35 GB 可用磁碟空間。下載量約 10.4 GB，其中 Google 的 recovery 檔案占 7.9 GB。
- Google 的 Android 工具：`setup.sh` 會下載 Android NDK 和 adb。請先閱讀適用於它們的 [Android SDK 授權協議](https://developer.android.com/studio/terms)。

```sh
git clone https://gitlab.com/aa22396584/googlebook-anywhere.git
cd googlebook-anywhere
mac/setup.sh --check
mac/setup.sh --download-recovery
```

最後一行會用 Google 的檔案和開放原始碼元件，在你的 Mac 上建置 App 和它的磁碟。其中 QEMU（含它的函式庫）和 Cuttlefish 的元件是現成的（[運作方式](#運作方式)）。我們在 M5 Ultra 上花了 8 到 12 分鐘，包含下載；較小的 Mac 或較慢的網路會更久。完成後會印出開啟 App 的指令：

```sh
open "$HOME/googlebook-mac/gbos-vm/work/host/Googlebook VM.app"
```

第一次啟動到 Android 設定畫面出現花了 14 秒（M6，n=3，較早版本的 App），因為虛擬硬碟和程式對這台 Mac 都是新的。之後的啟動比較快，見下方實測結果。如果你已經有 Google 的 build 17068098 檔案，可以用它代替下載。腳本只會讀取它。瀏覽器版和電腦版用的是另外的檔案，`setup.sh` 不接受：

```sh
mac/setup.sh --recovery <recovery.zip>
```

| 選項 | 作用 |
|---|---|
| `--check` | 說明這台 Mac 還缺什麼。不下載任何東西。 |
| `--recovery FILE` | 使用你手上的 Google `recovery.zip`。 |
| `--download-recovery` | 從 Google 讀取同一個檔案，只存下需要的部分。 |
| `GBOS_MAC_ROOT=DIR` | 改用 `~/googlebook-mac` 以外的資料夾：必須是新的或空的，路徑最長 43 個位元組。所有東西都在裡面建置和保存。 |
| `GBOS_JOBS=N` | 同時編譯的工作數，預設 8。 |

中斷之後再執行一次，就會從停下的地方繼續。`git pull` 之後也請再執行一次 `mac/setup.sh`：它會重建有變動的部分，以及用到這些部分的東西。你自己的虛擬磁碟只會建立一次，不會被換掉，所以裡面的 Android 會維持原來的版本；如果新建的比較新，`setup.sh` 會告訴你。你的虛擬磁碟就是資料夾 `gbos-vm/work/image`。要備份時，先把虛擬機關機，再把這個資料夾複製到 `googlebook-mac` 以外的地方，因為 `setup.sh` 重建之前會清掉裡面的其他資料夾。要全部移除時，先把虛擬機關機，再刪除資料夾。App 的設定由 macOS 保存，用 `defaults delete local.googlebook.viewer` 移除。

## 日常使用

- **關閉視窗**時，如果 Android 有 PIN 或密碼就會先鎖定，然後暫停虛擬機。再開啟 App，約 0.2 秒就回來。虛擬機會保留 30 分鐘，或到 macOS 記憶體不足為止；之後 Android 會正常關機。在那之前它會一直占用記憶體。設定裡可以關掉這個功能。
- **Mac 進入睡眠**時，會先暫停虛擬機。Mac 喚醒後，虛擬機會繼續執行並重新對時；視窗已經關閉的話，就維持暫停。目前只用模擬的 macOS 通知測試過，還沒有在真的睡眠過的 Mac 上試過。
- **Android 的螢幕變暗**時，它的處理器會保持清醒，這樣鍵盤和滑鼠才能喚醒螢幕。還沒有人回報在執行中的虛擬機裡測試過，也沒有測量這樣會多用多少電。
- App 選單的 **Shut Down and Quit** 會立刻將 Android 關機。
- **滑鼠**：點一下就會鎖進視窗，按 Control-Option 放開。Mac 和 Android 不共用剪貼簿。
- **按鍵**：Command 在 Android 裡是它自己的功能鍵，Command-C 會打開日曆。在 Android 裡複製和貼上，請用 Control-C 和 Control-V。
- **視窗**：形狀和虛擬機的螢幕相同。Settings > Resolution 從下一次啟動開始生效。
- **區域網路**：Android 進行設定時，macOS 會詢問是否允許「Googlebook VM」尋找區域網路上的裝置。**不回答也能上網**，由路由器提供 DNS 時（多數家庭是這樣）也一樣：在使用路由器當 DNS 的 Mac 上（M5 Ultra，macOS 27.2.1），詢問還開著的時候，查詢網域名稱和開啟網頁 3 次全部成功；我們的 M6 使用網際網路上的 DNS 伺服器，也一切正常。[Apple 的說明文件也寫了 DNS 的這個例外](https://developer.apple.com/documentation/technotes/tn3179-understanding-local-network-privacy)。這段期間連不到家裡網路上的其他裝置（兩台 Mac 共 12 次嘗試，成功 0 次）。**沒有測試**：按下「允許」或「不允許」之後的情況。按了「允許」，請當作每個 Android App 都連得到你家裡網路上的裝置。之後可以在「系統設定 > 隱私權與安全性 > 區域網路」更改。
- **啟動失敗時**：如果核心模組沒有載入，App 會說明，並改用 Android 原本較慢的方式再啟動一次。如果又提早結束，就不會再試。畫面會出現「Googlebook VM couldn't start」訊息，寫出原因和紀錄檔的路徑，按 OK 後 App 就結束。第二次啟動如果卡住，4 分鐘後也會這樣結束。紀錄檔是 `~/googlebook-mac/gbos-vm/work/logs/` 底下最新資料夾裡的 `serial.log`。那是 Android 自己的啟動紀錄，轉給別人之前請先看過。

## 哪些能用，哪些還不能

| | 狀態 |
|---|---|
| 設定精靈、PIN、桌面、視窗、應用程式 | 可用。沒有登入帳號時，桌面上 Google Tips App 的小工具過了 5 分鐘仍在轉圈，原因不明 |
| 繪圖 | OpenGL ES 和 Vulkan，由 Mac 的繪圖晶片處理。最高每秒 60 張。少數 WebGL 頁面可能選錯顏色（flat shading） |
| 影片 | 把影片當成材質來畫的 App 不會再自己結束，例如 Magic Pointer 的第一頁。那一頁由 YeiSimon 在 M5 的 Mac 上手動確認過（[pull request 1](https://github.com/akari-sora/googlebook-anywhere/pull/1)），我們自己還沒試過。依我們的計算，寬 720 像素的影片（手機直拍常見的尺寸）還是不能這樣畫 |
| 聲音、網路、鍵盤、滑鼠 | 可用。沒有測試麥克風 |
| 藍牙 | 只有虛擬的無線電，而且要裝了 Android 模擬器才有。不能配對真實的裝置 |
| 金鑰儲存 | 以軟體處理。沒有安全晶片，所以 Android 裡的任何東西都不能依賴硬體安全，雖然 Android 自己把這種儲存方式稱為「可信執行環境」（trusted environment） |
| 全螢幕 | 可用。虛擬機的螢幕形狀和 Mac 不同時，兩側或上下會有黑邊 |
| 設定 > 電池 | 顯示「Charging to 90%」，因為虛擬機回報自己接著底座供電。它沒有電池 |
| 相機、指紋、感應器 | 沒有 |
| 把 App 拿到另一台 Mac | 請在那台上重新建置。App 沒有 Apple 開發者簽章。在自己的 Mac 上建置的可以正常打開；如果帶有「從網路下載」的標記，macOS 不會打開它，會說 Apple 無法驗證這個 App，只提供「完成」與「丟到垃圾桶」 |

尚未測試或測量：M6 加 macOS 27.0 以外的任何 Mac（在 M5 Ultra 上啟動的那一次除外）、Mac 重新開機後的第一次啟動、Mac 真的進入睡眠（不論虛擬機正在執行或已經暫停），以及在比 M5 Ultra 小的機器上建置。暫停一小時的測試成功過一次，用的是較舊的映像。

## 實測結果

| 測量項目 | 這個專案 | 關閉我們的修改 | 次數 |
|---|---|---|---|
| 從關機狀態啟動：從打開 App 到登入畫面 | **2.75 秒**（2.73 到 2.84） | 18.06 秒（17.91 到 18.30） | 5 次與 5 次 |
| 虛擬機暫停時開啟 App：到鎖定畫面 | **0.20 秒**（0.18 到 0.21） | 0.20 秒：這些修改只影響啟動 | 5 次與 5 次 |
| 同上，暫停 45 秒之後，以及 10 分鐘之後 | 0.19 秒與 0.18 秒 | 未測量 | 5 次與 1 次 |
| 接著從輸入 PIN 到桌面 | 0.72 秒（0.52 到 0.73） | 未測量 | 5 次 |

- **條件**：2026 年 12 月 23 日，一台 Mac mini M6（24 GB 記憶體、macOS 27.0）。App 就是 `setup.sh` 建出來的那一個，用它自己的預設值：4 GB 記憶體、6 個處理器、Mac 的解析度（1920x1080）。App 在一台 M5 Ultra 上建置，再複製到 M6；它的磁碟是在 M6 上製作的，系統檔案的雜湊值相同。由 macOS 打開 App，和連按兩下相同。數字是中位數，括號裡是範圍。這裡的啟動是真正從關機開始，沒有使用存好的狀態。磁碟事先設定過（跑完設定、設好 PIN），再用同樣的設定啟動過三次，檔案已經在 Mac 的快取裡。兩種版本輪流執行：同一個 App，差別只在下面五個開關。如果某一次執行期間 macOS 壓縮或解壓縮超過 100 MiB 記憶體，那一次就不計入；這次一次都沒有發生。
- **在這些測量之後**，App 又改了一次：和 Command 一起按的鍵，以及 macOS 區域網路詢問裡的說明文字。再測一次：剛複製過去的 App 第一次啟動 5.70 秒，之後 2.70 到 2.75 秒（n=3）；再次打開 0.19 到 0.22 秒（n=4）。有一輪依照上面的規則不計入。
- **較早版本的 App** 測得的有：最後兩列（由測試工具啟動，虛擬機有 6 GB 記憶體、1280x800 的螢幕）、上面提到的第一次啟動，以及下面兩點裡的時間。之後我們移除了一個剪貼簿連接埠、一個節省記憶體的選項和軟體安全晶片，也改了視窗，以及失敗後的第二次啟動。用同樣的工具和設定，現在的版本從關機啟動是 2.39 秒（2.34 到 2.40 秒，n=4，另有一次依上面的標準不計入）；當時是 2.38 秒對 17.76 秒（n=4 與 5）。
- 「**登入畫面**」是指畫面從那一張開始就不再改變，只有最上方顯示時鐘的那一列例外：在三次有錄影的啟動裡，那一列晚了 0.3 到 0.4 秒才完整出現。時間依據的是 App 自己對每一張畫面的紀錄（[`bench/visible.py`](bench/visible.py)）。對 Mac 螢幕連續拍照的結果，都在那之後 0.2 秒以內出現。
- **再次開啟後**，最先看到的是關閉視窗當時的鎖定畫面。Android 自己畫的下一張（時間已更新）在開啟後 1.17 秒出現（0.20 至 1.19，n=6）。
- 每一次的結果：[App 的預設值，以及每項修改單獨的影響](../showcase/results/2026-12-23-mac-default-settings.json)；較早版本的[啟動](../showcase/results/2026-12-23-mac-start.json)，以及[暫停和檢查](../showcase/results/2026-12-23-mac-app.json)。

## 為什麼啟動比較快

18.06 秒裡，大部分都在等虛擬機沒有的東西。每項修改都有開關可以還原；「花費」是只關掉那一項時，啟動多花的時間（各 n=3）。有些等待是同時進行的：五項加起來是 17.4 秒，五項一起則省下 15.3 秒。

| 原因 | 花費 | 還原 |
|---|---|---|
| Android 在等一顆不存在的安全晶片 | 9.9 秒 | `GB_HVF_TPM0_PLACEHOLDER=0` |
| 系統已經準備好了，開機動畫還要播完 | 3.8 秒 | `GB_HVF_NO_BOOTANIM=0` |
| Android 會等每一張比它更早存在的 USB 音效卡 | 2.2 秒 | `GB_HVF_SOUND_BUS=0` |
| 太晚回報接了電源，Android 播放插上充電器的動畫 | 1.3 秒 | `GB_HVF_EARLY_POWER=0` |
| Android 在等 111 個核心模組、六項磁碟設定和鍵盤 | 0.2 秒 | `GB_HVF_FAST_INIT=0` |

替代品只是一個空的資料夾，放在晶片原本該在的位置，唯一的作用是結束等待。想使用它的程式還是會得到錯誤，只是錯誤訊息不同。不論有沒有它，金鑰都由軟體保管。核心模組現在和其他工作同時載入，全部就緒之後 Android 才會開啟你的資料。如果 10 秒內沒有載入，虛擬機會在碰到你的資料之前停下來。

## 運作方式

1. `setup.sh` 取得開源的部分，並依照 [`inputs.tsv`](inputs.tsv) 核對每個檔案的 SHA-256。它把 Google 的檔案讀過一次，原樣留下虛擬機需要的分割區。
2. 屬於硬體的那個分割區會為虛擬機重新建置：顯示、聲音、藍牙和金鑰儲存來自 Android 自己的虛擬裝置 Cuttlefish，取自 Android 公開建置頁面的 build 16373615。如果 Google 移除那個 build，在這個專案換用另一個之前，`setup.sh` 就無法完成。
3. [UTM](https://github.com/utmapp/UTM) 的 QEMU 透過 Apple 的 Hypervisor 執行虛擬機。虛擬機裡的 Mesa 和 Mac 上的 virglrenderer 把繪圖交給 Metal。
4. App 負責顯示畫面，以及啟動和暫停虛擬機。

最後，`setup.sh` 會用雜湊值比對建出來的映像和我們測試過的是否相同。

## 安全與隱私

- **虛擬磁碟是一般的檔案。** Android 會加密自己的資料，但保管金鑰的是同一台虛擬機裡的程式，不是晶片。拿到這個檔案的人有可能猜出短的 PIN。請開啟 FileVault：Mac 遺失時，真正保護虛擬機的是它。
- **暫停中的虛擬機會保留它的記憶體**，包括儲存空間的金鑰，即使畫面已經鎖定。macOS 會加密換出到磁碟的內容。
- 每次安裝都會產生自己的偵錯金鑰（adb），並把公開的那一半放進自己的映像。沒有任何連接埠通往虛擬機裡面，除非你用 `--adb-port` 啟動 `gbos-run`，而那也只在 127.0.0.1 上接聽。
- **往外的路是開著的。** 能上網的 Android App 都可以透過位址 10.0.2.2，連到在你的 Mac 自己的 127.0.0.1 上接聽的程式；macOS 不會為此詢問。家裡網路上的裝置則取決於區域網路的那個詢問（見上文）。如果你的 Mac 用路由器當 DNS，路由器不受這個詢問限制：詢問還開著的時候，Android 就能連上它的設定頁面。
- 如果裝了 Android 模擬器，虛擬藍牙只會在 Mac 自己的本機位址（loopback）上接聽（用它的 1.0.29 版看到的），沒有密碼；Mac 上的其他程式，或 Android 裡的 App，都有可能加入。不想要的話，請在 App 的設定裡關掉藍牙。
- 重新建置的分割區沒有 Google 的簽章，所以虛擬機啟動時沒有 Android 的開機驗證（verified boot）。
- Google 的檔案、由它做出的映像和 App 都留在你的 Mac 上。請不要轉給別人。

## 檔案與測試

| 路徑 | 內容 |
|---|---|
| `setup.sh`、`inputs.tsv` | 建置腳本，以及所有下載項目和 SHA-256 的清單 |
| `build/` | 工具、原始碼、Mac 端和 Android 端 |
| `disk/` | 讀取 Google 的檔案，建置硬體分割區和磁碟；`reset-disk.py` 可以恢復成出廠狀態 |
| `host/` | App、執行程式，以及 QEMU 的啟動程式 |
| `patches/` | 我們對 gbos-vm、virglrenderer、Mesa 和 CocoaSpice 的修改 |
| `bench/` | 上面的時間是怎麼量的 |

這些測試不需要網路、Google 的檔案或虛擬機。最後一個會在副本裡逐一拿掉檢查，如果沒有測試發現就算失敗：

```sh
bash tests/mac/setup-test.sh
bash tests/mac/run-test.sh          # 需要 Apple 的 Command Line Tools
python3 -I tests/mac/disk-test.py
python3 -I tests/mac/window-test.py # 也需要 Command Line Tools
python3 -I tests/mac/mutate.py
```

`tests/mac/guest-yv12-test.sh` 不在其中：它在已經啟動的虛擬機裡執行，檢查四種尺寸的影片畫面顏色對不對。預期 720x1280 不會通過。

## 授權與致謝

衍生自 gbos-vm 的部分和 gbos-vm 一樣是 MIT；我們自己的腳本和整個 repo 相同，是 GPL-3.0-or-later。對照表在 [LICENSES.md](LICENSES.md)，也列出在你的 Mac 上建置的每個部分的來源和授權。

感謝 [gbos-vm](https://github.com/skylartaylor/gbos-vm)，以及 [UTM](https://github.com/utmapp/UTM) 和它的 QEMU、virglrenderer、CocoaSpice 版本，還有 [Mesa](https://mesa3d.org)、[MoltenVK](https://github.com/KhronosGroup/MoltenVK)、[QEMU](https://www.qemu.org) 和 Android Cuttlefish 團隊。
