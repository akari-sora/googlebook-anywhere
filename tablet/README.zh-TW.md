# 以 App 在 Android 平板上執行 Googlebook OS

[English](README.md) · **繁體中文** · [简体中文](README.zh-CN.md) · [日本語](README.ja.md)

以 App 的形式執行 Google 官方的 Googlebook OS（arm64 版），和平板原本的 Android 並存。這是 [Googlebook Anywhere](../README.zh-TW.md) 的一部分。

**開發中**。目前還沒有東西可以下載，也還沒有日期。等 App 之間隔離的修復通過我們的全部測試，就會推出第一個測試版。程式碼還不在這個 repo 裡。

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
| 放在背景 | Android 會暫停這個 App，也可能結束裡面的程式，包括還開著的 |
| 我們為了加快啟動而停用的部分 | Googlebook OS 的 24 個背景套件。所以少了這些功能：語音辨識和朗讀、App 要求選擇的憑證（金鑰鏈）、健康資料同步、Android Switch、跨裝置服務、AI 桌布，以及部分系統清單的更新。我們沒有逐一試過。先前幾組測試裡，凡是開啟加速設定的，列印也是停用的；現在不再停用。12 月 24 日我們用較新的測試版本第一次試著列印，沒有成功：列印視窗裡看得到網頁，但存成 PDF 時出現錯誤。我們正在找原因。[完整名單](../docs/BENCHMARKS.zh-TW.md#平板) |
| 聲音 | 還沒有 |
| 用實體鍵盤打字 | 剛點進文字欄位就打字，字可能會晚一秒左右才出現；在點下去的同一瞬間打字，常常會出錯。Chrome 剛啟動的片刻，網址列可能又會取消剛才的點按，打的字就不見了，這時請再點一次、重新輸入。這是在 Android 模擬器上看到的，平板上還沒檢查過。[測試次數](../docs/BENCHMARKS.zh-TW.md#late-keys) |
| 螢幕鍵盤 | 螢幕上不會出現可以點的字母（在模擬器上看到的），所以目前打字需要實體鍵盤：就算沒有接，我們的 App 也會告訴 Googlebook OS 已經接上了。12 月 23 日在平板上用較舊的版本、關閉這項設定時，可以在螢幕上打字。我們正在處理 |
| Google 的錄音程式「Recorder」 | 啟動後大約兩秒內就自己關閉。Googlebook OS 開機後也會自己啟動它；12 月 23 日的 24 次開機裡，有 14 次看到它關閉。可能是它會檢查執行環境，這部分我們不更動 |
| 安裝和更新 App | 在 Googlebook OS 裡安裝或更新的 App，如果是為 Android 14 或更新版本製作的，目前還無法啟動。內建 App 的更新也一樣：Chrome 更新之後就打不開。連上網路一段時間後，就算沒有人登入，Play 商店也會更新自己和 Google Play 服務，之後兩者都不能用。映像檔裡原本的 App 不受影響。這是在 Android 模擬器上看到的，在平板上沒有看到；正在處理 |
| App 之間的隔離 | 還沒有：Googlebook OS 裡的 App 可以讀到另一個 App 的私人檔案。請不要在裡面登入重要的帳號。這是在 Android 模擬器上看到的。修復已經寫好，正在測試，測試沒有全部通過就不會推出 App。這個修復由專案擁有者認可，沒有經過獨立的第三方檢查 |
| 下載 | 還沒有 |

我們在一台 Galaxy Tab S9 上實測過。其他平板都還沒有測試過。

## 速度

[![平板上 Googlebook OS 開機後第一次啟動 Chrome，關閉和開啟我們的加速設定並排，以實際速度播放。關閉時，計時停在 42.37 秒；開啟時，網頁在 8.07 秒完成，計時到 Chrome 的訊息消失才停，是 11.51 秒](../showcase/tablet-chrome.webp)](../showcase/tablet-chrome.mp4)

左邊關閉我們的加速設定，右邊開啟，兩邊都以實際速度播放（12 月 23 日）；0 秒時的粉紅色畫面，是測試工具送出啟動指令的記號。影片選的是每一邊最接近中位數的那一次，兩次同樣接近時取較早的：關閉時的第 4 次（AA4），42.37 秒；開啟時的第 4 次（AB4），8.07 秒。畫面裡 Chrome 的訊息「Chrome is loading flags from a command-line file …」來自我們 App 的 renderer 設定，兩邊都有。到 8.07 秒，右邊的網頁已經完成，但訊息還蓋住看得到的最後幾行；計時繼續，到訊息消失才停，這一次是 11.51 秒。[影片](../showcase/tablet-chrome.mp4)

Googlebook OS 開機後第一次啟動 Chrome，從送出啟動指令到 example.com 網頁完整顯示：各啟動 12 次（第二個表格各 20 次）的中位數，在一台 Galaxy Tab S9 上測得。兩欄都是我們 App 的同一個測試版本。測試工具在 Googlebook OS 回報開機完成後約 37 秒啟動 Chrome，這時系統還在忙著完成自己的啟動。

| 12 月 23 日 | 關閉加速設定 | 開啟加速設定 |
|---|---|---|
| 網頁完成 | 42.3 秒 | **8.05 秒**，5.2 倍速（95% 信賴區間 4.9 到 6.6 倍） |
| 網頁完成，訊息也消失 | 42.3 秒 | **11.5 秒**，3.6 倍速（95% 信賴區間 3.5 到 4.0 倍） |

這則訊息由 Chrome 顯示，是我們 App 的設定引起的。開啟設定的 12 次啟動，網頁完成時它都還蓋住看得到的最後幾行。兩個倍數都只捨不入。12 月 20 日用較舊的版本測試時，每一次啟動都沒有出現這則訊息：關閉設定是 41.5 秒，開啟設定是 8.6 秒。但兩邊各只有 3 次，錄影方式也不同，而且我們自己加的一個步驟可能讓 41.5 秒變長（[詳細說明](../docs/BENCHMARKS.zh-TW.md#平板)）。

開啟設定時，上面列出的 24 個背景套件不會執行。省下的時間有一部分來自這裡：在先前的測試裡，單獨使用這項設定就讓時間大約減半。不靠這一項，其他設定也能讓啟動快很多。以下是同樣的測試，但不使用這項設定，兩邊各啟動 20 次：

| 12 月 23 日深夜到 24 日 | 關閉加速設定 | 開啟其他加速設定 |
|---|---|---|
| 網頁完成 | 44.8 秒 | **14.5 秒**，3.1 倍速（95% 信賴區間 2.8 到 3.3 倍） |
| 網頁完成，訊息也消失 | 44.8 秒 | **15.1 秒**，2.9 倍速（95% 信賴區間 2.7 到 3.1 倍） |

這個結果請當作大約三倍速來看；這裡的倍數同樣只捨不入。開啟其他設定的 20 次啟動裡，有 18 次在網頁完成時，訊息還蓋住看得到的最後幾行。沒看到完整網頁的啟動：關閉設定時 1 次，開啟其他設定時 0 次。這項設定和其他設定各占多少，不能用這兩個表格算出來。先前的測試結果：[詳細說明](../docs/BENCHMARKS.zh-TW.md#平板)。

Googlebook OS 回報開機完成 5 分鐘後才第一次開啟 Chrome，直到頁面顯示完成：打開加速設定時，速度是關閉時的 2.6 倍（單組比較為 1.7 到 2.8 倍），關閉時 5.55 秒，打開時 2.08 秒，各 6 次的中位數，使用同一個測試版本。這時系統已經先在背景啟動過 Chrome，12 次都是如此。這幾次都沒有出現 Chrome 自己的訊息，所以沒有第二個數字。這是 12 月 24 日下午另外一輪測試，不能和本頁其他啟動時間相比。加速設定打開時，有 24 個背景套件是關閉的。

啟動指令由測試工具送出，Chrome 先前已經編譯好。影片裡是兩邊各一次的啟動，表格裡是中位數。每一次啟動的時間、所有條件和先前的測試：[docs/BENCHMARKS.zh-TW.md](../docs/BENCHMARKS.zh-TW.md#平板)。

## 運作方式

1. App 會把官方 arm64 映像裡的程式當成一般行程啟動。沒有虛擬機器，這些程式直接在平板的處理器和核心上執行。
2. 它們的畫面顯示在 App 自己的視窗裡，繪圖經由 Mesa 專案的 Turnip，也就是這台平板繪圖晶片的驅動程式。
3. 平板原本的 Android 維持原樣，一直在底下執行。App 不用 root，也不用解鎖 bootloader。
