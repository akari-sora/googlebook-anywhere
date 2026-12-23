# ![Googlebook Anywhere](showcase/hero.svg)

讓 Google 官方的 **Googlebook OS**（Android 17 桌面版）在原本不支援的裝置上執行：電腦、瀏覽器分頁、Mac，以及還在開發中的 Android 平板。

[English](README.md) · **繁體中文** · [简体中文](README.zh-CN.md) · [日本語](README.ja.md)

![瀏覽器分頁裡的 Googlebook OS，實際速度：開啟頁面約 0.3 秒後，先前存好的桌面就出現，接著開啟「設定」和「檔案」](showcase/browser-return.webp)

瀏覽器分頁，實際速度：再次造訪時，直接從存好的桌面開始（之前已放著等過一次，大約兩分鐘），接著開啟「設定」和「檔案」。第一次使用要花的時間明顯較長。[完整影片（1080p）](showcase/browser-return.mp4) · 看不到圖片時，請到[專案頁面](https://gitlab.com/aa22396584/googlebook-anywhere)。

> 這不是 Google 的官方專案。repo 裡沒有任何 Google 的檔案：官方映像由你自己向 Google 下載，或由腳本在你的電腦上下載，建置和存放也都在你這邊。
>
> **Google 對映像的條款。** Google 的[下載頁面](https://developers.google.com/googlebook)寫著：“Recovery image files are provided solely for use on your personal or organization-managed Googlebook devices and may not be disassembled, decompiled, reverse engineered, modified, or redistributed except as expressly permitted by the license terms accompanying your device.”（我們的翻譯：recovery 映像檔僅供在你個人的、或由組織管理的 Googlebook 裝置上使用；除非裝置隨附的授權條款明文允許，否則不得反組譯、反編譯、進行逆向工程、修改或再散布。）本專案不含任何 Google 的檔案，也沒有取得 Google 的許可。請自行閱讀條款，並判斷你是否可以這樣使用這個映像。

## 四種執行方式

| 電腦 | 瀏覽器 | Mac | 平板 |
|---|---|---|---|
| ![Acer Chromebook Spin 714 實機的歡迎畫面](showcase/module-pc.webp) | ![瀏覽器分頁裡的桌面，開著「設定」和「檔案」兩個視窗](showcase/module-browser.webp) | ![Mac 虛擬機裡的 Googlebook OS 桌面，沒有登入帳號](showcase/module-mac.webp) | ![在 Android 平板上用 Chrome 開啟網頁](showcase/module-tablet.webp) |
| **已發布，v0.3.6** | **新增** | **新增** | **開發中** |

- **電腦**：用隨身碟或內建硬碟，讓 x86-64 電腦開機進入 Googlebook OS。我們在一台 Acer Chromebook Spin 714（KANO）工程樣機上實測過。[快速開始](#電腦) · [完整手冊](docs/PC.md)
- **瀏覽器**：用你選的映像檔，在一個瀏覽器分頁裡啟動 arm64 版。我們用 Chrome 159 在 Apple 晶片的 Mac 上實測過。[快速開始](#瀏覽器) · [詳細說明](web/README.zh-TW.md)
- **Mac**：在虛擬機裡執行 arm64 版，顯示在自己的視窗裡，由你的 Mac 從原始碼建置。我們在一台 Mac mini M6（macOS 27.0）上實測過。[快速開始](#mac) · [詳細說明](mac/README.zh-TW.md)
- **平板**：以 App 的形式執行 arm64 版，和平板原本的 Android 並存，不用 root，也不用解鎖 bootloader。還沒有下載檔。我們在一台 Galaxy Tab S9 上實測過。[目前進度](tablet/README.zh-TW.md)

## 快速開始

### 電腦

需要一台 Linux x86-64 電腦（或 Windows 加 WSL2、macOS 加 Docker）、80 GB 可用磁碟空間和一支隨身碟。要下載 7.7 GB，建置約 10 到 30 分鐘。`install/install.sh --check-host` 會檢查這台電腦是否具備建置需要的一切，並列出缺少的套件，不會下載任何東西。

```sh
git clone https://gitlab.com/aa22396584/googlebook-anywhere.git
cd googlebook-anywhere
install/install.sh --work ~/gbos-work
sudo install/write-usb.sh ~/gbos-work/build/image/googlebook-kano.img /dev/disk/by-id/usb-<你的隨身碟>
```

最後一行會清空隨身碟。Spin 714 要先換成 [UEFI 韌體](docs/FIRMWARE.md)，這一步有可能讓機器變磚。其他電腦請先讀[其他 x86-64 電腦](docs/PC.md#其他-x86-64-電腦實驗性v02)：那個機型設定還在實驗階段。

| 實機（KANO）歡迎畫面 | 實機（KANO）設定精靈 | QEMU，`generic-x86` 設定 |
|---|---|---|
| ![KANO 實機的歡迎畫面](docs/images/kano-welcome.png) | ![KANO 實機的設定精靈](docs/images/kano-setup.png) | ![QEMU 裡 generic-x86 映像的歡迎畫面](docs/images/generic-x86-qemu.png) |

- 下載與版本說明：[GitLab Releases](https://gitlab.com/aa22396584/googlebook-anywhere/-/releases)（目前版本：[版本說明](docs/RELEASE-NOTES.md)，先前版本：[版本紀錄](docs/RELEASE-HISTORY.md)）
- 完整手冊原本就是這一頁，現在移到 [docs/PC.md](docs/PC.md)：<a id="一眼看懂"></a>[一眼看懂](docs/PC.md#一眼看懂) · <a id="畫面"></a>[畫面](docs/PC.md#畫面) · <a id="現況kano-實機"></a>[實機現況](docs/PC.md#現況kano-實機) · <a id="安裝步驟"></a><a id="1-換成-uefi-韌體一次"></a><a id="2-建置映像在你的電腦上約-1030-分鐘不含-77-gb-下載"></a><a id="3-寫入隨身碟並開機"></a><a id="4-裝到-kano-的內建碟安裝碟"></a>[安裝步驟](docs/PC.md#安裝步驟) · <a id="其他-x86-64-電腦實驗性v02"></a>[其他 x86-64 電腦](docs/PC.md#其他-x86-64-電腦實驗性v02) · <a id="回報你的機器"></a>[回報你的機器](docs/PC.md#回報你的機器) · <a id="文件"></a>[全部文件](docs/PC.md#文件) · <a id="開發者"></a>[開發者](docs/PC.md#開發者)

### 瀏覽器

需要 macOS 或 Linux、Chrome、git、curl、Node.js 24 以上，以及 Docker。我們自己的三個元件還沒有放進任何發布版，所以要用 Docker 從原始碼建置。第一次建置，我們實測花了 26 到 40 分鐘。建置約需 15 GB 磁碟空間，下載約需 9 GB，其中 Google 的檔案就占 7.7 GB；另外要留 11 GB 給瀏覽器。

目前測試過的是：在 Linux（arm64）電腦上建置，以及在 Apple 晶片的 Mac 上用 Chrome 159 開啟頁面。還沒測試過：在 macOS 或 x86-64 電腦上建置，以及在 Linux、Windows 或其他瀏覽器上開啟頁面。

```sh
git clone https://gitlab.com/aa22396584/googlebook-anywhere.git
cd googlebook-anywhere
web/run.sh --build --download-recovery
```

在同一台電腦的 Chrome 開啟它印出的網址，再在頁面上選擇 recovery 檔案。桌面準備好之後，再放著大約兩分鐘不要操作，只需要這樣做一次；之後每次造訪，應用程式都會開得更快。瀏覽器會替下次造訪保留什麼、全部選項，以及目前的限制，見 [web/README.zh-TW.md](web/README.zh-TW.md)。

### Mac

需要一台 Apple 晶片的 Mac、macOS 14 以上、Apple 的 Command Line Tools（`xcode-select --install`），以及約 35 GB 可用磁碟空間。下載量約 10.7 GB，其中 Google 的檔案占 7.9 GB。建置在 M5 Ultra 上花了 8 到 10 分鐘。沒有做好的 App 可以下載，全部都在你的 Mac 上建置。

目前測試過的是：在 M5 Ultra 上建置，以及在 Mac mini M6（macOS 27.0）上執行虛擬機。它以 macOS 14 以上為目標建置，但還沒有在其他版本上執行過。

```sh
git clone https://gitlab.com/aa22396584/googlebook-anywhere.git
cd googlebook-anywhere
mac/setup.sh --check
mac/setup.sh --download-recovery
```

完成後會印出開啟 App 的指令。從關機狀態打開 App，2.78 秒後出現登入畫面。關閉視窗會暫停虛擬機，再開啟 App 只要 0.20 秒就回到鎖定畫面。虛擬機沒有安全晶片，所以金鑰以軟體儲存。選項、限制和每個數字的來源：[mac/README.zh-TW.md](mac/README.zh-TW.md)。它建立在 Skylar Taylor-Barrick 的 [gbos-vm](https://github.com/skylartaylor/gbos-vm) 之上。

### 平板

開發中，目前還沒有東西可以下載。我們的 App 會把官方 arm64 映像裡的程式當成一般行程啟動，並把畫面顯示在自己的視窗裡；平板原本的 Android 一直在底下執行。目前還沒有聲音。

![在平板上用 Chrome 開啟網頁，修改前後並排，以 4 倍速播放：41.5 秒與 8.6 秒](showcase/tablet-chrome.webp)

啟動後第一次開啟 Chrome，**速度是原來的 3.5 到 4.8 倍**：2026 年 12 月 20 日從 41.5 秒降到 8.6 秒，12 月 22 日換了版本再測，從 32.0 秒降到 9.25 秒。都在同一台 Galaxy Tab S9 上，各測 3 次取中位數；12 月 22 日修改後的單次結果落在 5.8 到 13.5 秒之間。12 月 23 日用更新的版本又測了兩組，6 種設定共啟動 72 次，中位數在 8.6 到 11.6 秒之間，其中 2 次網頁沒有出現；那天沒有重測修改前的版本，所以沒有倍數可比。影片是 12 月 20 日的測試。[完整影片](showcase/tablet-chrome.mp4)

這些倍數有兩個前提：Android 對背景行程數量的限制當時沒有生效，而且那台平板上的 Chrome 已經編譯好。限制生效時啟動 12 次，速度和沒有限制時差不多（中位數 11.6 與 11.1 秒），也沒有行程因為這項限制而被結束。另外測過一次：所有東西都開著，在背景放了 21 分鐘，同樣沒有行程因為這項限制而結束；桌面只花 0.7 秒就回到畫面上，網頁、觸控、按鍵和檔案都正常。不過 Android 因為記憶體不足，結束了裡面的一些程式，包括開著 shell 的「終端機」。App 在背景時會被 Android 暫停，裡面的程式這段時間不會繼續執行。每一次的結果和目前的限制：[tablet/README.zh-TW.md](tablet/README.zh-TW.md)。

## 實測結果

| 測量項目 | 本專案 | 比較對象 | 次數 |
|---|---|---|---|
| 瀏覽器，再次造訪：到第一個畫面 | **0.31 秒** | 1.06 秒，[wasmdroid](https://github.com/Aditya1404Sal/wasmdroid) | 10 輪，輪流執行 |
| 瀏覽器，再次造訪：到叫回的系統回應一個指令 | **0.54 秒** | 1.45 秒，wasmdroid | 同樣這 10 輪 |
| 平板，第一次開啟 Chrome：到網頁出現 | **8.6 到 11.6 秒**，四組測試的中位數 | 32.0 與 41.5 秒，我們修改之前，前兩組 | 前兩組各 3 次，後兩組每種設定 11 或 12 次 |
| Mac，虛擬機從關機狀態啟動：到登入畫面 | **2.38 秒** | 17.76 秒，關閉我們的修改 | 4 次與 5 次 |

瀏覽器兩列的測量條件：一台 Apple 晶片（M6）的 Mac、無視窗模式的 Chromium 159；兩邊的檔案都從同一台電腦讀取，而且已經在檔案快取裡；系統和螢幕大小不同；每 50 毫秒取樣一次畫面。我們的桌面是頁面第二次存下來的那一份，也就是放著大約兩分鐘不操作之後存的；從第一次存的桌面開始時，回應指令的時間大約是兩倍。數字是中位數，以 `web/` 的 commit `6de22d8` 測得。[每一次的結果](web/bench/results/2026-12-23-return-visit.json)

平板那一列的測量條件：一台 Galaxy Tab S9，上面的 Chrome 已經編譯好，Android 的背景行程數量限制只在 12 月 23 日六種設定中的兩種生效（中位數 11.6 與 10.4 秒）。[每一次的結果](tablet/README.zh-TW.md)

Mac 那一列的測量條件：一台 M6 晶片的 Mac；虛擬機從關機狀態啟動，沒有使用存好的狀態；虛擬機的磁碟事先設定過（跑完設定精靈、設好 PIN）；檔案已經在 Mac 的快取裡。兩種版本輪流執行，數字是中位數。我們的第五次因為 Mac 記憶體不足而不計入；算進去的話，中位數是 2.39 秒。以上數字是由測試工具啟動 App 測得。由 macOS 打開（和連按兩下相同）時，到登入畫面是 2.78 秒，再次打開到鎖定畫面是 0.20 秒（各為 6 次的中位數）。每一次的結果：[冷啟動](showcase/results/2026-12-23-mac-start.json)、[App](showcase/results/2026-12-23-mac-app.json)

![再次造訪並排比較：本專案 0.31 秒後顯示桌面，wasmdroid 1.06 秒後顯示手機畫面](showcase/browser-race.webp)

實際速度，在同一台電腦上分開執行，兩邊各取最接近中位數的一次：0.31 秒與 1.06 秒。[完整影片](showcase/browser-race.mp4)

- **兩個瀏覽器專案執行的是不同的系統。** 我們用的是官方桌面版映像，解析度 1920x1080、8 個虛擬處理器；wasmdroid 是手機螢幕大小的 LineageOS，4 個虛擬處理器。這些數字只比較存好的系統多快回來。
- **第一個畫面就是完整的桌面**，工作列、圖示和行事曆卡片都在，只有時鐘還停在存下來的那一刻；出現的速度是 wasmdroid 的 3.4 倍（中位數分別是 314.5 與 1064.5 毫秒）。
- **兩邊都從頭啟動系統時，我們的第一次造訪明顯比 wasmdroid 慢**，而且在那之前要先讀取一次 Google 的檔案。wasmdroid 平常的第一次造訪，是從它的伺服器載入一份已經存好的手機系統；我們不能提供這種檔案，因為裡面會包含 Google 的程式碼。正式的測量數字之後補上，會計時到圖示都出現、點擊有反應為止。
- 電腦實機上哪些功能能用、各是怎麼確認的，見[電腦手冊的現況表](docs/PC.md#現況kano-實機)。

## 運作方式

![示意圖：電腦、瀏覽器、平板三個模組裡，哪些來自 Google、哪些是本專案、哪些是其他開源專案、哪些是你的裝置原有的](showcase/how-it-works.zh-TW.svg)

- **電腦**：腳本把官方映像改成可以從 UEFI 開機的映像，換上配合機型的 vendor 分割區，並用你自己的金鑰簽章。
- **瀏覽器**：Linux 和一顆 arm64 處理器以 WebAssembly 執行。官方分割區不做任何修改，只供讀取；畫面經由 WebGL 交給你的顯示卡繪製。
- **Mac**：QEMU 在虛擬機裡執行官方分割區，屬於硬體的部分重新建置；畫面經由 Mesa 和 virglrenderer 交給 Metal 繪製。
- **平板**：沒有虛擬機。映像裡的程式直接在平板的處理器和核心上執行。

## 安全須知

- **電腦**：寫入隨身碟會清空它；要裝到內建硬碟，請看[專用說明](docs/INSTALL-INTERNAL.md)。更換 Chromebook 的韌體有可能讓機器無法開機。映像已移除已知的韌體更新程式；[擋掉了什麼、還有哪些問題沒解決](docs/SAFETY.md)。
- **瀏覽器**：伺服器只回應你自己的電腦（127.0.0.1）。Google 的檔案和存好的桌面都放在瀏覽器的私有儲存空間，不會上傳。Android 的 SELinux 保護在這裡只記錄、不阻擋，所以不要在裡面輸入重要的資料。在桌面上做的變更不會保留。
- **Mac**：虛擬磁碟是一般的檔案，金鑰由軟體保管；Mac 遺失時，保護它的是 FileVault。關閉視窗後暫停的虛擬機最多保留記憶體 30 分鐘，其中包括金鑰。[詳細說明](mac/README.zh-TW.md#安全與隱私)
- **平板**：不用 root，也不用解鎖 bootloader。

## 常見問題

**該先試哪一個？** 先試瀏覽器，它不會動到你的硬碟和韌體。電腦模組適合想在實機上真正使用 Googlebook OS 的人。

**我的電腦能用嗎？** 我們只實測過一個機型。[其他 x86-64 電腦](docs/PC.md#其他-x86-64-電腦實驗性v02)還在實驗階段；最舊可以用哪些處理器，見[相容性說明](docs/COMPATIBILITY.md)。其他機器的回報對我們最有幫助。

**作業系統是從哪裡來的？** 從 Google 自己的下載伺服器，直接到你的電腦。這個 repo 只有腳本、修補檔和文件，沒有 Google 的檔案。

**瀏覽器版有網路、聲音和鍵盤嗎？** 還沒有。滑鼠可以用。平板版目前也還沒有聲音。

**平板 App 什麼時候可以下載？** 還沒有日期。

## 目錄屬於哪個模組

<a id="repo-結構"></a>

| 模組 | 目錄 |
|---|---|
| 電腦 | `install/`、`base/`、`builder/`、`profiles/`、`tools/`、`tests/`（[各目錄的內容](docs/PC.md#repo-結構)） |
| 瀏覽器 | [`web/`](web/README.zh-TW.md)、`tests/web/` |
| Mac | [`mac/`](mac/README.zh-TW.md)、`tests/mac/` |
| 平板 | [`tablet/`](tablet/README.zh-TW.md)：目前只有說明頁，程式碼還不在這個 repo 裡 |
| 共用 | `docs/`、`showcase/`（圖片與影片，以及產生它們的腳本） |

## 參與貢獻

其他機器的測試回報、錯誤回報和 merge request 請送到 [GitLab](https://gitlab.com/aa22396584/googlebook-anywhere)。[GitHub 上的副本](https://github.com/akari-sora/googlebook-anywhere)是唯讀鏡像。請先看[貢獻說明](docs/CONTRIBUTING.md)。

## 授權

GPL-3.0-or-later，Copyright 2026 ImL1s（[全文](LICENSE)）。例外：`tools/minigbm/` 的部分檔案（[清單](docs/PC.md#授權)），以及 `web/` 和 `mac/`，其中衍生自其他專案的檔案沿用原專案的授權（清單：[web](web/LICENSES.md)、[mac](mac/LICENSES.md)）。瀏覽器模組以 Pooya Parsa 的 [unkernel](https://github.com/pithings/unkernel) 和 Aditya Salunkhe 的 [wasmdroid](https://github.com/Aditya1404Sal/wasmdroid) 為基礎。圖片裡的文字以 SIL Open Font License 授權的字型繪製。

Googlebook、Android 和 Chrome 是 Google 產品的名稱。本專案與 Google 沒有關係。
