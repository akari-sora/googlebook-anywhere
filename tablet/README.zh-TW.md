# 以 App 在 Android 平板上執行 Googlebook OS

[English](README.md) · **繁體中文** · [简体中文](README.zh-CN.md) · [日本語](README.ja.md)

以 App 的形式執行 Google 官方的 Googlebook OS（arm64 版），和平板原本的 Android 並存。這是 [Googlebook Anywhere](../README.zh-TW.md) 的一部分。

**開發中**。目前還沒有東西可以下載，也還沒有日期。程式碼還不在這個 repo 裡。

[![安裝 App：繪製的 Galaxy Tab S9，螢幕上是 Googlebook 桌面的實機截圖，Chrome 開著 iana.org](../showcase/way-app.zh-TW.webp)](../showcase/way-app.zh-TW.mp4)

這段錄影剪掉了：登入、等待的時間，以及大約 9 秒，這段時間 Chrome 會顯示它從檔案載入設定。其中一項是我們的 App 設定的。

> 這不是 Google 的官方專案。
>
> **Google 對映像的條款**。Google 的[下載頁面](https://developers.google.com/googlebook)寫著：“Recovery image files are provided solely for use on your personal or organization-managed Googlebook devices and may not be disassembled, decompiled, reverse engineered, modified, or redistributed except as expressly permitted by the license terms accompanying your device.”（我們的翻譯：復原映像檔（recovery image）僅供在你個人的、或由組織管理的 Googlebook 裝置上使用；除非裝置隨附的授權條款明文允許，否則不得反組譯、反編譯、進行逆向工程、修改或再散布。）同一頁還寫明，下載和使用這套軟體須遵守 [Google 服務條款](https://policies.google.com/terms)和 [Google 隱私權政策](https://policies.google.com/privacy)。本專案不含 Google 復原映像裡的任何檔案，也沒有取得 Google 的許可。請自行閱讀條款，並判斷你是否可以這樣使用這個映像。

## 哪些能用，哪些還不能

| | 狀態 |
|---|---|
| 桌面、視窗、工作列 | 我們測試時可以用 |
| Chrome | 可以開啟網頁 |
| Chrome 會顯示的一行字 | "Chrome is loading flags from a command-line file. Stability and security may be affected."（Chrome 正從命令列檔案載入旗標，穩定性和安全性可能受影響。）原因是我們的 App 設定了一個 Chrome 選項（`--javaless-renderers=disabled`） |
| Android 的背景行程數量限制 | 可以維持開啟：測過啟動 12 次，以及一次在背景放 21 分鐘 |
| 放在背景 | Android 會暫停這個 App，也可能結束裡面的程式，例如開著的「終端機」 |
| 我們為了加快啟動而停用的部分 | Googlebook OS 的 25 個背景套件。所以少了這些功能：語音辨識和朗讀、App 要求選擇的憑證（金鑰鏈）、健康資料同步、Android Switch、跨裝置服務、AI 桌布，以及部分系統清單的更新。我們沒有逐一試過。這裡列出的啟動中，凡是開啟加速設定的，列印也是停用的；最新的版本不再停用列印，但我們還沒有試過列印。[完整名單](../docs/BENCHMARKS.zh-TW.md#平板) |
| 聲音 | 還沒有 |
| Google 的錄音程式「Recorder」 | 啟動後大約兩秒內就自己關閉。Googlebook OS 開機後也會自己啟動它；12 月 23 日的 24 次開機裡，有 14 次看到它關閉。可能是它會檢查執行環境，這部分我們不更動 |
| 安裝和更新 App | 在 Googlebook OS 裡安裝或更新的 App，如果是為 Android 14 或更新版本製作的，目前還無法啟動。內建 App 的更新也一樣：Chrome 更新之後就打不開。連上網路一段時間後，就算沒有人登入，Play 商店也會更新自己和 Google Play 服務，之後兩者都不能用。映像檔裡原本的 App 不受影響。這是在 Android 模擬器上看到的，在平板上沒有看到；正在處理 |
| App 之間的隔離 | 還沒有：Googlebook OS 裡的 App 可以讀到另一個 App 的私人檔案。請不要在裡面登入重要的帳號。這是在 Android 模擬器上看到的；正在處理 |
| 下載 | 還沒有 |

我們在一台 Galaxy Tab S9 上實測過。其他平板都還沒有測試過。

## 速度

[![在平板上用 Chrome 開啟網頁，關閉和開啟我們的加速設定並排，以 4 倍速播放：41.5 秒與 8.6 秒](../showcase/tablet-chrome.webp)](../showcase/tablet-chrome.mp4)

左邊關閉我們的加速設定，右邊開啟，以 4 倍速播放（2026 年 12 月 20 日）。[影片](../showcase/tablet-chrome.mp4)

Googlebook OS 開機後第一次啟動 Chrome，從送出啟動指令到網頁完整顯示。數字都是中位數，在同一台 Galaxy Tab S9 上測得，上面的 Chrome 已經編譯好。啟動指令由測試工具送出。每一列的兩欄都是我們 App 的同一個版本。

| | 關閉加速設定 | 開啟加速設定 |
|---|---|---|
| 12 月 20 日 | 41.5 秒 | **8.6 秒**，4.8 倍速 |
| 12 月 22 日 | 32.0 秒 | **9.25 秒**，3.5 倍速 |
| 12 月 22 日深夜到 23 日 | 37.1 秒 | **8.85 秒**，4.2 倍速 |
| 12 月 23 日，6 種設定 | 沒有測 | **8.6 到 11.6 秒** |

關閉加速設定的那一邊，我們自己的啟動腳本在每次開機後，還會把 Chrome 和另外六個 App 重新編譯一遍。這個步驟是我們自己在 12 月 10 日加的，其中一項加速設定會把它關掉。這一邊可能因此比較慢。

省下的時間，有很大一部分來自不再執行的程式：其中一項加速設定會停用上面列出的 25 個套件。12 月 20 日較早的一組測試，中位數是：全部關閉 46.0 秒，只開啟這一項 24.6 秒，其他設定也開啟 9.0 秒。不靠這一項，其他設定也能省下很多時間，兩者的效果有重疊：[詳細說明](../docs/BENCHMARKS.zh-TW.md#平板)。

**最新的設定，12 月 23 日**。開機後第一次啟動 Chrome，從送出啟動指令到 example.com 網頁完整顯示：和我們自己先前的設定相比，中位數 12.4 秒 → 6.95 秒，成對測試 20 次。畫面上出現第一段文字：11.8 秒 → 6.9 秒，20 次裡有 19 次較快。

那 6 種設定的 72 次啟動裡，有 2 次網頁沒有出現。只適合在同一列裡比較。每一次啟動的時間和所有條件：[docs/BENCHMARKS.zh-TW.md](../docs/BENCHMARKS.zh-TW.md#平板)。

## 運作方式

1. App 會把官方 arm64 映像裡的程式當成一般行程啟動。沒有虛擬機器，這些程式直接在平板的處理器和核心上執行。
2. 它們的畫面顯示在 App 自己的視窗裡，繪圖經由 Mesa 專案的 Turnip，也就是這台平板繪圖晶片的驅動程式。
3. 平板原本的 Android 維持原樣，一直在底下執行。App 不用 root，也不用解鎖 bootloader。
