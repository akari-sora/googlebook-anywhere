# 瀏覽器模組：在瀏覽器分頁裡執行 Googlebook OS

[English](README.md) · **繁體中文** · [简体中文](README.zh-CN.md) · [日本語](README.ja.md)

用你下載的 recovery 檔案，在一個 Chrome 分頁裡啟動 Google 官方的 Googlebook OS（arm64 版）。這是 [Googlebook Anywhere](../README.zh-TW.md) 的一部分。

[![實際速度：叫回存好的桌面，再開啟「設定」和「檔案」](../showcase/browser-return.webp)](../showcase/browser-return.mp4)

再次造訪，實際速度。[影片（1080p）](../showcase/browser-return.mp4)

> 這不是 Google 的官方專案。repo 裡沒有任何 Google 的檔案：官方映像由你向 Google 下載，並且只留在你的電腦上。
>
> **Google 對映像的條款。** Google 的[下載頁面](https://developers.google.com/googlebook)寫著：“Recovery image files are provided solely for use on your personal or organization-managed Googlebook devices and may not be disassembled, decompiled, reverse engineered, modified, or redistributed except as expressly permitted by the license terms accompanying your device.”（我們的翻譯：recovery 映像檔僅供在你個人的、或由組織管理的 Googlebook 裝置上使用；除非裝置隨附的授權條款明文允許，否則不得反組譯、反編譯、進行逆向工程、修改或再散布。）本專案不含任何 Google 的檔案，也沒有取得 Google 的許可。請自行閱讀條款，並判斷你是否可以這樣使用這個映像。

## 快速開始

需要 macOS 或 Linux、Chrome、git、curl、Node.js 24 以上，以及 Docker。可用磁碟空間：建置 15 GB、下載 9 GB、瀏覽器 11 GB。第一次建置，我們實測花了 26 到 40 分鐘。

```sh
git clone https://gitlab.com/aa22396584/googlebook-anywhere.git
cd googlebook-anywhere
web/run.sh --build --download-recovery
```

1. 在同一台電腦的 Chrome 開啟它印出的網址。
2. 在頁面上選擇 recovery 檔案，頁面只讀取一次。
3. 等到畫面下方出現**準備好了**，在 Apple M6 上大約要 75 秒。完成之前，點擊不會有作用。
4. 再放著大約兩分鐘不要操作，[只需要這樣做一次](#再次造訪)。之後每次造訪，應用程式都會開得更快。

在終端機按 Ctrl-C 就會結束伺服器。已經有 recovery 檔案的話，用它代替下載：

```sh
web/run.sh --build --recovery <recovery.zip>
```

[![第一次造訪，以 10 倍速播放：頁面讀取 recovery 檔案、Android 啟動、桌面出現](../showcase/browser-first.webp)](../showcase/browser-first.mp4)

第一次造訪，以 10 倍速播放。[影片](../showcase/browser-first.mp4)

## 哪些能用，哪些還不能

| | 狀態 |
|---|---|
| 桌面、視窗、工作列 | 可以用 |
| 滑鼠 | 可以用 |
| 觸控 | 已實作，還沒有測試 |
| 「設定」和「檔案」 | 存好第二次之後，3.7 秒和 3.6 秒就能開啟；在那之前要 11 到 25 秒 |
| 網路、聲音、鍵盤 | 還沒有 |
| 設定精靈 | `run.sh` 印出的網址會略過它 |
| 關閉分頁後的檔案和設定 | 不會保留 |

- **我們實測過**：在 Apple M6 的 Mac 上用 Chrome 159 開啟頁面、在 Linux（arm64）電腦上建置，recovery build 是 16560795。
- **還沒測試過**：在 Linux、Windows、其他瀏覽器或其他處理器上開啟頁面，以及在 macOS 或 x86-64 電腦上建置。

## 速度

再次造訪時，存好的桌面 **0.31 秒**就回到畫面上，**0.54 秒**就能回應指令；這是從第二次存的桌面開始，在 Apple M6 上測得。執行手機系統的 [wasmdroid](https://github.com/Aditya1404Sal/wasmdroid)，我們測到的是 1.06 秒和 1.45 秒。我們的第一次造訪明顯比 wasmdroid 慢。所有條件和每一次的結果：[docs/BENCHMARKS.zh-TW.md](../docs/BENCHMARKS.zh-TW.md#瀏覽器)。

## 再次造訪

第一次啟動只需要一次。桌面啟動好之後、你還沒操作之前，頁面就會把它存進瀏覽器，之後每次造訪都從那裡開始。

![再次造訪時的頁面：存好的桌面下方有一行字說明變更不會保留，旁邊是兩個刪除用的按鈕](../showcase/browser-saved.zh-TW.webp)

**第二次儲存。** 第一次啟動之後，Android 還有工作要完成。等它做完，頁面會再存一次，之後應用程式就會開得更快。畫面下方那行字會請你等一下，在 Apple M6 上大約兩分鐘。這段時間請讓分頁留在最前面，也不要點桌面；點了就會停止等待，下次造訪再試一次。

- **在桌面上做的變更不會保留。** 下次造訪，還是從同一個存好的桌面開始。
- 存好的桌面沒有加密，只留在這台電腦的這個瀏覽器裡。
- 不想保留的話，取消勾選檔案選擇欄旁邊的方塊；這樣每次造訪都要花大約一分鐘啟動。
- 畫面下方的按鈕可以刪除存好的桌面，或把你的映像檔一起刪除。
- Chrome 或這個頁面更新之後，會再做一次第一次啟動。
- 存好的桌面連續兩次無法啟動，或磁碟太慢而存不下來時，頁面會告訴你，並且不再儲存。按**再試一次**就會重新開始儲存。

## 選項

| 選項 | 作用 |
|---|---|
| `--build` | 在 Docker 容器裡從原始碼建置核心、繪圖元件和開機映像。第二次執行會沿用已經建好的檔案。 |
| `--recovery FILE` | 核對這個檔案是不是我們測試用的那一份。 |
| `--download-recovery` | 先從 Google 下載那個檔案（7.7 GB）。中斷後再執行一次就會接著下載。 |
| `--port N` | 改用 8498 以外的連接埠。 |
| `--check` | 把所有檔案準備好並核對，但不啟動伺服器。 |

快取放在 `~/.cache/googlebook-web`，可以用 `GBOS_WEB_CACHE` 改位置。

## 磁碟空間與記憶體

- **建置**：約 15 GB。我們自己的三個元件還沒有放進任何發布版，所以要用 Docker 從原始碼建置。
- **下載**：約 9 GB，其中 Google 的 recovery 檔案占 7.7 GB。用 `--recovery` 指定的檔案只會核對，不會複製。
- **瀏覽器**：11 GB，你的映像檔最多 8 GB，啟動好的桌面最多 3 GB。頁面只保留映像裡需要的 3.4 GB。沒有空間存第二次時，就保留第一次存的桌面。
- **記憶體**：大約需要 4.4 GB 可用記憶體。

## 運作方式

1. `run.sh` 下載或建置開源的部分，依 [`inputs.tsv`](inputs.tsv) 逐一核對 SHA-256，再於 127.0.0.1 提供頁面。
2. 頁面從 Google 的檔案解出三個分割區（system、system_ext、product），放進瀏覽器的私有儲存空間。內容不做任何修改，只供讀取。另外從第四個分割區 system_b 保留應用程式預先編譯好的程式碼，不留大型的 AI 模型檔。
3. [unkernel](https://github.com/pithings/unkernel) 以 WebAssembly 執行 Linux 和一顆 arm64 處理器。我們的小型開機映像會啟動官方分割區裡 Android 自己的第一支程式。第一次造訪時，還會用映像自己的工具編譯 SELinux 政策，結果留在瀏覽器裡。
4. 系統裡和硬體有關的部分，來自 wasmdroid 發布版附的 LineageOS 虛擬機映像。
5. Android 的畫面經由 virglrenderer 和 WebGL 2，在你的顯示卡上繪製。
6. 第一次啟動之後，頁面會把執行中系統的記憶體和畫面資料寫進瀏覽器的儲存空間，等 Android 沒有工作要做時再存一次；下次造訪直接載入，不必重新開機。

## 安全與隱私

- 伺服器只在 127.0.0.1 上接收連線，不回應其他位址。不會上傳任何東西。
- Google 的分割區和存好的桌面都放在這個瀏覽器的私有儲存空間。存好的桌面沒有加密。要刪除時，按畫面下方的按鈕即可。
- Android 的 SELinux 保護在這個模組裡只記錄、不阻擋。不要在裡面輸入重要的資料。

## 檔案與測試

| 路徑 | 內容 |
|---|---|
| `run.sh`、`build.sh`、`inputs.tsv` | 啟動、從原始碼建置，以及所有輸入檔和它們的 SHA-256 |
| `page/` | 頁面和它的本機伺服器 |
| `kernel/` | 對 unkernel 和 Linux 的修補檔，以及建置腳本 |
| `guest/` | 我們的開機映像：第一支程式和啟動用的檔案 |
| `source/` | 建置出的檔案所用原始碼的清單，以及把它們打包成一個檔的腳本 |
| `bench/` | 測量程式、每一次的結果，以及儲存功能的測試 |
| `tools/` | 把 vendor 分割區排成正確的順序 |

測試不需要網路、Docker 或瀏覽器。最後一個會在副本裡逐一拿掉各項檢查，沒有測試發現就算失敗：

```sh
bash tests/web/run-sh-test.sh
bash tests/web/source-test.sh      # Linux only
node --no-warnings tests/web/page-test.mjs
node --no-warnings web/bench/snap-limit-test.mjs
node --no-warnings web/bench/snap-sum-test.mjs
python3 -I tests/web/mutate.py
```

## 授權與致謝

這個目錄有不只一種授權，對照表在 [LICENSES.md](LICENSES.md)。我們自己寫的程式與整個 repo 相同，是 GPL-3.0-or-later：頁面、`run.sh`、`build.sh`、測速工具，以及開機映像裡我們自己的程式。控制核心與繪圖元件建置過程的兩支腳本是 GPL-2.0-or-later，因為它們屬於那兩個 GPL-2.0 作品的原始碼。衍生自 unkernel、wasmdroid、Linux 和 virglrenderer 的部分沿用原專案的授權。建置出的核心整體是 GPL-2.0-only。建置出的檔案要附上的聲明在 [NOTICES.txt](NOTICES.txt)。`web/build.sh source OUT` 會把這些檔案的完整原始碼打包成一個約 370 MB 的封存檔，放進資料夾 `OUT`；需要 Docker，以及 `web/` 裡沒有未提交變更的 git checkout。

這個模組以 Pooya Parsa 的 [unkernel](https://github.com/pithings/unkernel) 和 Aditya Salunkhe 的 [wasmdroid](https://github.com/Aditya1404Sal/wasmdroid) 為基礎。沒有他們的成果，就沒有這個模組。
