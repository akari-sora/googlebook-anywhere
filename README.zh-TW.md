# ![Googlebook Anywhere](showcase/hero.svg)

讓 Google 官方的 **Googlebook OS**（Android 17 桌面版）在原本不支援的裝置上執行：電腦、瀏覽器分頁，以及還在開發中的 Android 平板。

[English](README.md) · **繁體中文** · [简体中文](README.zh-CN.md) · [日本語](README.ja.md)

![瀏覽器分頁裡的 Googlebook OS，實際速度：開啟頁面半秒後，先前存好的桌面就出現，接著開啟「設定」和「檔案」](showcase/browser-return.webp)

瀏覽器分頁，實際速度：叫回先前存好的桌面，再開啟「設定」和「檔案」。[完整影片（1080p）](showcase/browser-return.mp4)

> 這不是 Google 的官方專案。repo 裡沒有任何 Google 的檔案：官方映像由你自己向 Google 下載，或由腳本在你的電腦上下載，建置和存放也都在你這邊。

## 三種執行方式

| 電腦 | 瀏覽器 | 平板 |
|---|---|---|
| ![Acer Chromebook Spin 714 實機的歡迎畫面](showcase/module-pc.webp) | ![瀏覽器分頁裡的桌面](showcase/module-browser.webp) | ![Android 平板上的「檔案」視窗](showcase/module-tablet.webp) |
| **已發布，v0.3.5** | **全新** | **開發中，還沒有下載檔** |
| 讓 x86-64 電腦從隨身碟或內建硬碟開機。 | 用你選的映像檔，在一個瀏覽器分頁裡啟動 arm64 版。 | 以 App 的形式執行 arm64 版，和平板原本的 Android 並存。不用 root，也不用解鎖 bootloader。 |
| 我們在一台 Acer Chromebook Spin 714（KANO）工程樣機上實測過。 | 我們在 Apple 晶片的 Mac 上用 Chromium 實測過。 | 我們在一台 Galaxy Tab S9 上實測過。 |
| [快速開始](#電腦) · [完整手冊](docs/PC.md) | [快速開始](#瀏覽器) · [詳細說明](web/README.zh-TW.md) | [目前進度](#平板) |

## 快速開始

### 電腦

需要一台 Linux x86-64 電腦（或 Windows 加 WSL2、macOS 加 Docker）、80 GB 可用磁碟空間和一支隨身碟。要下載 7.7 GB，建置約 10 到 30 分鐘。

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

需要 macOS 或 Linux、Chrome、git、curl、Node.js 24 以上，以及 Docker。我們自己的三個元件還沒有放進任何發布版，所以要用 Docker 從原始碼建置。建置約需 15 GB 磁碟空間，下載約需 9 GB，其中 Google 的檔案就占 7.7 GB。

```sh
git clone https://gitlab.com/aa22396584/googlebook-anywhere.git
cd googlebook-anywhere
web/run.sh --build --download-recovery
```

在同一台電腦的 Chrome 開啟它印出的網址，再在頁面上選擇 recovery 檔案。怎麼把執行中的桌面留到下次、全部選項，以及目前的限制，見 [web/README.zh-TW.md](web/README.zh-TW.md)。

### 平板

目前還沒有東西可以下載。我們的 App 會把官方 arm64 映像裡的程式當成一般行程啟動，並把畫面顯示在自己的視窗裡；平板原本的 Android 一直在底下執行。

![在平板上用 Chrome 開啟網頁，修改前後並排，以 4 倍速播放：41.5 秒與 8.6 秒](showcase/tablet-chrome.webp)

開發中，還沒有下載檔。等到 Chrome 顯示出網頁：修改前 41.5 秒，修改後 8.6 秒（快 4.8 倍）。各取 3 次的中位數，2026 年 12 月 20 日在一台 Galaxy Tab S9 上測得；當時 Android 沒有執行背景行程數量的限制。那項限制生效時，這個 App 還不能穩定執行。[完整影片](showcase/tablet-chrome.mp4)

## 實測結果

| 測量項目 | 本專案 | 比較對象 | 次數 |
|---|---|---|---|
| 瀏覽器，再次造訪：到第一個畫面 | **0.51 秒** | 1.06 秒，[wasmdroid](https://github.com/Aditya1404Sal/wasmdroid) | 10 輪，輪流執行 |
| 瀏覽器，第一次造訪：到主畫面程式顯示在最前面 | 41.2 秒，**較慢** | 30.5 秒，wasmdroid | 5 輪，輪流執行 |
| 平板：到 Chrome 顯示出網頁 | **8.6 秒** | 41.5 秒，我們修改之前 | 各 3 次 |

![再次造訪並排比較：本專案約半秒後顯示桌面，wasmdroid 約一秒後顯示手機畫面](showcase/browser-race.webp)

實際速度，在同一台電腦上分開執行兩次。[完整影片](showcase/browser-race.mp4)

- **兩個瀏覽器專案執行的是不同的系統。** 我們用的是官方桌面版映像，解析度 1920x1080、8 個虛擬處理器；wasmdroid 是手機螢幕大小的 LineageOS，4 個虛擬處理器。這些數字只比較存好的系統多快回來。
- **我們的第一次造訪比較慢**，而且需要 Google 的檔案（只讀取一次）。wasmdroid 也可以下載一份已經存好的手機系統直接啟動；我們不能提供這種檔案，因為裡面會包含 Google 的程式碼。
- 瀏覽器的數字是中位數，在一台 Apple M6 的 Mac 上用無視窗模式的 Chromium 測得，所有檔案都已經在同一台電腦上。測量之後，我們又加快了再次造訪的速度。
- 電腦實機上哪些功能能用、各是怎麼確認的，見[電腦手冊的現況表](docs/PC.md#現況kano-實機)。

## 運作方式

![示意圖：電腦、瀏覽器、平板三個模組裡，哪些來自 Google、哪些是本專案、哪些是其他開源專案、哪些是你的裝置原有的](showcase/how-it-works.zh-TW.svg)

- **電腦**：腳本把官方映像改成可以從 UEFI 開機的映像，換上配合機型的 vendor 分割區，並用你自己的金鑰簽章。
- **瀏覽器**：Linux 和一顆 arm64 處理器以 WebAssembly 執行。官方分割區不做任何修改，只供讀取；畫面經由 WebGL 交給你的顯示卡繪製。
- **平板**：沒有虛擬機。映像裡的程式直接在平板的處理器和核心上執行。

## 安全須知

- **電腦**：寫入隨身碟會清空它；要裝到內建硬碟，請看[專用說明](docs/INSTALL-INTERNAL.md)。更換 Chromebook 的韌體有可能讓機器無法開機。映像已移除已知的韌體更新程式；[擋掉了什麼、還有哪些問題沒解決](docs/SAFETY.md)。
- **瀏覽器**：伺服器只回應你自己的電腦（127.0.0.1）。Google 的檔案和存好的桌面都放在瀏覽器的私有儲存空間，不會上傳。Android 的 SELinux 保護在這裡只記錄、不阻擋，所以不要在裡面放重要的東西。
- **平板**：不用 root，也不用解鎖 bootloader。

## 常見問題

**該先試哪一個？** 先試瀏覽器，它不會動到你的硬碟和韌體。電腦模組適合想在實機上真正使用 Googlebook OS 的人。

**我的電腦能用嗎？** 我們只實測過一個機型。[其他 x86-64 電腦](docs/PC.md#其他-x86-64-電腦實驗性v02)還在實驗階段；最舊可以用哪些處理器，見[相容性說明](docs/COMPATIBILITY.md)。其他機器的回報對我們最有幫助。

**作業系統是從哪裡來的？** 從 Google 自己的下載伺服器，直接到你的電腦。這個 repo 只有腳本、修補檔和文件，沒有 Google 的檔案。

**瀏覽器版有網路、聲音和鍵盤嗎？** 還沒有。滑鼠可以用。

**平板 App 什麼時候可以下載？** 還沒有日期。

## 目錄屬於哪個模組

<a id="repo-結構"></a>

| 模組 | 目錄 |
|---|---|
| 電腦 | `install/`、`base/`、`builder/`、`profiles/`、`tools/`、`tests/`（[各目錄的內容](docs/PC.md#repo-結構)） |
| 瀏覽器 | [`web/`](web/README.zh-TW.md)、`tests/web/` |
| 平板 | 還不在這個 repo 裡 |
| 共用 | `docs/`、`showcase/`（圖片與影片，以及產生它們的腳本） |

## 參與貢獻

其他機器的測試回報、錯誤回報和 merge request 請送到 [GitLab](https://gitlab.com/aa22396584/googlebook-anywhere)。[GitHub 上的副本](https://github.com/akari-sora/googlebook-anywhere)是唯讀鏡像。請先看[貢獻說明](docs/CONTRIBUTING.md)。

## 授權

GPL-3.0-or-later，Copyright 2026 ImL1s（[全文](LICENSE)）。例外：`tools/minigbm/` 的部分檔案（[清單](docs/PC.md#授權)），以及 `web/`，其中每個檔案沿用原作品的授權（[清單](web/LICENSES.md)）。瀏覽器模組以 Pooya Parsa 的 [unkernel](https://github.com/pithings/unkernel) 和 Aditya Salunkhe 的 [wasmdroid](https://github.com/Aditya1404Sal/wasmdroid) 為基礎。圖片裡的文字以 SIL Open Font License 授權的字型繪製。

Googlebook、Android 和 Chrome 是 Google 產品的名稱。本專案與 Google 沒有關係。
