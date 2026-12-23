# 以 App 在 Android 平板上執行 Googlebook OS

[English](README.md) · **繁體中文** · [简体中文](README.zh-CN.md) · [日本語](README.ja.md)

以 App 的形式執行 Google 官方的 Googlebook OS（arm64 版），和平板原本的 Android 並存。這是 [Googlebook Anywhere](../README.zh-TW.md) 的一部分。

**開發中**。目前還沒有東西可以下載，也還沒有日期。程式碼還不在這個 repo 裡。

![在 Android 平板上用 Chrome 開啟網頁](../showcase/way-app.zh-TW.webp)

> 這不是 Google 的官方專案。
>
> **Google 對映像的條款**。Google 的[下載頁面](https://developers.google.com/googlebook)寫著：“Recovery image files are provided solely for use on your personal or organization-managed Googlebook devices and may not be disassembled, decompiled, reverse engineered, modified, or redistributed except as expressly permitted by the license terms accompanying your device.”（我們的翻譯：recovery 映像檔僅供在你個人的、或由組織管理的 Googlebook 裝置上使用；除非裝置隨附的授權條款明文允許，否則不得反組譯、反編譯、進行逆向工程、修改或再散布。）同一頁還寫明，下載和使用這套軟體須遵守 [Google 服務條款](https://policies.google.com/terms)和 [Google 隱私權政策](https://policies.google.com/privacy)。本專案不含 Google 復原映像裡的任何檔案，也沒有取得 Google 的許可。請自行閱讀條款，並判斷你是否可以這樣使用這個映像。

## 哪些能用，哪些還不能

| | 狀態 |
|---|---|
| 桌面、視窗、工作列 | 我們測試時可以用 |
| Chrome | 可以開啟網頁 |
| Android 的背景行程數量限制 | 可以維持開啟：測過啟動 12 次，以及一次在背景放 21 分鐘 |
| 放在背景 | Android 會暫停這個 App，也可能結束裡面的程式，例如開著的「終端機」 |
| 聲音 | 還沒有 |
| Google 的錄音程式「Recorder」 | 啟動大約一秒後就自己關閉（看過一次）。可能是它會檢查執行環境，這部分我們不更動 |
| 下載 | 還沒有 |

我們在一台 Galaxy Tab S9 上實測過。其他平板都還沒有測試過。

## 速度

[![在平板上用 Chrome 開啟網頁，修改前後並排，以 4 倍速播放：41.5 秒與 8.6 秒](../showcase/tablet-chrome.webp)](../showcase/tablet-chrome.mp4)

用 Chrome 開啟網頁，修改前後的比較，以 4 倍速播放（2026 年 12 月 20 日）。[影片](../showcase/tablet-chrome.mp4)

啟動後第一次開啟 Chrome，到網頁出現為止。數字都是中位數，在同一台 Galaxy Tab S9 上測得，上面的 Chrome 已經編譯好。

| | 修改前 | 修改後 |
|---|---|---|
| 12 月 20 日 | 41.5 秒 | **8.6 秒**，4.8 倍速 |
| 12 月 22 日，換了版本 | 32.0 秒 | **9.25 秒**，3.5 倍速 |
| 12 月 23 日，更新的版本，6 種設定 | 當天沒有測 | **8.6 到 11.6 秒** |

12 月 23 日的 72 次啟動裡，有 2 次網頁沒有出現。只適合同一天互相比較。每一次啟動的時間和所有條件：[docs/BENCHMARKS.zh-TW.md](../docs/BENCHMARKS.zh-TW.md#平板)。

## 運作方式

1. App 會把官方 arm64 映像裡的程式當成一般行程啟動。沒有虛擬機器，這些程式直接在平板的處理器和核心上執行。
2. 它們的畫面顯示在 App 自己的視窗裡，繪圖經由 Mesa 專案的 Turnip，也就是這台平板繪圖晶片的驅動程式。
3. 平板原本的 Android 維持原樣，一直在底下執行。App 不用 root，也不用解鎖 bootloader。
