# 以 App 在 Android 平板上執行 Googlebook OS

[English](README.md) · **繁體中文** · [简体中文](README.zh-CN.md) · [日本語](README.ja.md)

> **這是測試版（0.1.0）。**
>
> - **請不要在裡面登入重要的帳號。**
> - 請當作裡面的各個 App 之間沒有隔離。我們對隔離的修復由專案擁有者認可，沒有經過獨立的第三方檢查。
> - 這個安裝包目前只在模擬器上跑過，我們還沒有在平板上啟動過它。2027 年 1 月 1 日，我們用同一份原始碼的兩個未公開測試版（開關設定和公開的安裝包不同），在一台 Samsung Galaxy Tab S9 上做了兩次短測試，一共啟動 8 次。所有點按都由測試程式送出，沒有人動手。每次都進到桌面；「檔案」兩次都打開；用圖示開 Chrome，四次裡成功三次；用螢幕鍵盤輸入一個網址，先短暫出現錯誤頁，之後網頁才打開。
> - 這不是 Google 的官方專案。
>
> **Google 對映像的條款**。Google 的[下載頁面](https://developers.google.com/googlebook)寫著：“Recovery image files are provided solely for use on your personal or organization-managed Googlebook devices and may not be disassembled, decompiled, reverse engineered, modified, or redistributed except as expressly permitted by the license terms accompanying your device.”（我們的翻譯：復原映像檔（recovery image）僅供在你個人的、或由組織管理的 Googlebook 裝置上使用；除非裝置隨附的授權條款明文允許，否則不得反組譯、反編譯、進行逆向工程、修改或再散布。）同一頁還寫明，下載和使用這套軟體須遵守 [Google 服務條款](https://policies.google.com/terms)和 [Google 隱私權政策](https://policies.google.com/privacy)。本專案不含 Google 復原映像裡的任何檔案，也沒有取得 Google 的許可。請自行閱讀條款，並判斷你是否可以這樣使用這個映像。

以 App 的形式執行 Google 官方的 Googlebook OS（arm64 版），和平板原本的 Android 並存。這是 [Googlebook Anywhere](../README.zh-TW.md) 的一部分。

**[下載測試版 0.1.0](https://gitlab.com/aa22396584/googlebook-anywhere/-/releases/tablet-v0.1.0)** · [安裝步驟](#安裝) · [已知問題](#已知問題)

[![安裝 App：繪製的 Galaxy Tab S9，螢幕上是 Googlebook 桌面的實機截圖，Chrome 開著 iana.org](../showcase/way-app.zh-TW.webp)](../showcase/way-app.zh-TW.mp4)

這段影片是用較早的測試版本錄的，剪掉了：登入、等待的時間，以及大約 9 秒，這段時間 Chrome 會顯示它從檔案載入設定。其中一項是我們的 App 設定的。

## 需要準備什麼

- **一台 Galaxy Tab S9，系統是 Android 16**。我們只在一台 Galaxy Tab S9 上測試過，其他平板都沒有。App 可以安裝在 Android 15 或更新的版本上，需要 64 位元 ARM 處理器和 8 GB 記憶體。如果它知道自己在你的裝置上跑不起來，會直接告訴你。
- **11 GB 的可用空間**。其中 2.8 GB 是從 Google 下載的檔案。
- **Wi-Fi 和充電器**。電量低於 15% 時，要接上充電器才能開始設定。
- **鍵盤**。目前打字需要接鍵盤。

不需要 root，不用解鎖 bootloader，也不用 Google 帳號。

## 安裝

1. 在平板上打開[發布頁面](https://gitlab.com/aa22396584/googlebook-anywhere/-/releases/tablet-v0.1.0)，下載 `googlebook-tablet-0.1.0.apk`。檢查碼在旁邊的 `.sha256` 檔案裡。
2. 打開下載好的檔案。Android 會問，是否允許你用來打開檔案的 App（例如瀏覽器）安裝來路不明的應用程式。選擇允許，然後安裝。裝好之後可以再把這個權限關掉。
3. 在平板的 App 清單裡打開 **Googlebook Anywhere**。這個 App 不含 Google 的檔案。它會先顯示 Google 的條款，請讀完。
4. 如果你決定繼續，就點「我已閱讀條款：從 Google 下載（2.8 GB）」。App 會從 Google 自己的伺服器（dl.google.com）下載復原映像，逐一檢查每個檔案，再解開。連線中斷的話，重新開始就好，檢查過的部分會保留。如果你已經有這個映像，就點「我已閱讀條款：使用我已有的 recovery.zip」。
5. 接著 Googlebook OS 會自己啟動，進入 Google 的設定流程。不登入 Google 帳號也能走完，我們就是這樣做的。

Samsung 的 Auto Blocker 可能會擋下不是從商店來的 App，Google Play 安全防護（Play Protect）也可能會問你要不要檢查這個 App。這兩種情況，我們還沒有用這個版本試過。

如果 App 顯示「Google 更換了這個 App 所用的檔案」，請找這個 App 的新版本。

**離開和回來**：按主畫面鍵離開 App，回來時會接著剛才的地方。如果把它從最近使用的 App 裡滑掉，或關掉它的視窗，下次整個系統會重新啟動。

## 更新和移除

- **更新**：從[發布頁面](https://gitlab.com/aa22396584/googlebook-anywhere/-/releases)下載新的 APK，打開它。不要先移除舊版本，否則裡面的東西會全部刪除。這個 App 不會自己更新。
- **更新做不到的事**：更新這個 App，沒辦法換掉已安裝系統裡的每一個部分。如果之後的版本修正了其中某個部分，系統就要重新安裝，存在裡面的東西會全部消失。
- **移除**：和其他 App 一樣解除安裝。Googlebook OS 連同裡面所有的 App、檔案、設定和金鑰都會刪除。清除這個 App 的資料也一樣。沒有備份。

## 哪些能用

| | 狀態 |
|---|---|
| 桌面、視窗、工作列 | 我們測試時可以用 |
| Chrome | 可以開啟網頁 |
| 聲音 | 在平板上聽到過 |
| 滑鼠 | 在平板上，用 Android 自己的測試工具做出來的滑鼠：移動游標可以用。滾輪、選取文字和右鍵在錄影裡看得到有作用，但我們的測試沒有把它們算進去。開啟、移動、縮放和關閉視窗是用指令測的，可以用，沒有經過滑鼠裝置。沒有試過：真的滑鼠，不管是接線或藍牙 |
| App | 為 Android 14 或更新版本製作的 App 也能啟動（在模擬器上看到的）。我們從來沒有登入過 Google 帳號，所以沒有試過從 Google Play 取得 App |
| Android 的背景行程數量限制 | 可以維持開啟：用較早的測試版本測過啟動 12 次，以及一次在背景放 21 分鐘 |
| 放在背景 | Android 會暫停這個 App，也可能結束裡面的程式，包括還開著的 |

我們用更早的測試版本在一台 Galaxy Tab S9 上實測過，這一頁寫到「平板上」指的都是那些版本。其他平板都還沒有測試過。這一頁寫到「模擬器」的地方，是在模擬器上看到的，不是在平板上。

## 已知問題

### 檔案和 Google 的程式

| | 會發生什麼 |
|---|---|
| 儲存檔案 | 檔案還不能存到「下載」；列印成 PDF 時看得到預覽，但存不起來。 |
| Google 的更新 | 這個版本裡，Googlebook OS 內的 Google 程式不會更新，安全性更新也包括在內。Google Play 會試著更新，然後放棄。 |
| 錄音程式 | Google 的錄音程式「Recorder」打不開。它有自己的保護，會防範被更動過的系統，這部分我們不更動。 |
| 終端機 | 這個版本裡，終端機還不能用。 |
| 少了四個 App | Google 的四個 App 不在 App 清單裡：iOS hub、Tips，以及兩個工廠測試工具。它們需要藍牙介面，或只有真正的裝置才有的服務，一打開就會關閉。 |
| 只用 Wi-Fi 下載 | 裡面的系統把網路當成計量付費的連線。設定成「僅限 Wi-Fi」的下載可能會一直等下去（在模擬器上用終端機時看到的）。 |
| 關於裝置 | 「關於裝置」顯示「Model: unknown」（型號：不明）。這是我們刻意保留的：映像裡原本的值會是一台真實電腦的名稱。 |

### 打字、Chrome 和視窗

| | 會發生什麼 |
|---|---|
| 打字 | 目前打字需要接鍵盤。 |
| 網址列的第一個字母 | 接著鍵盤時，如果在點下網址列的同一瞬間開始打字，Chrome 網址列可能會漏掉第一個字母。在模擬器上，完全不停頓時 16 個網址沒有一個完整，停頓 0.06 秒以上時 48 個全部完整；還沒有人在平板上數過。 |
| 剛啟動時的網址列 | Chrome 剛啟動後，游標可能又會離開網址列。這時打的字會不見，最多是整個網址（在模擬器上，點下去後 0.8 秒內開始打的字都看到過）。請再點一次網址列，重新輸入。 |
| 分頁很多時 | 分頁開得很多，或接連打開好幾個程式時，回到較早的分頁，Chrome 可能會重新載入。已經打在那個分頁裡的字會不見。 |
| 後面的視窗 | 前面視窗後方的網頁可能會被結束，就算視窗還看得到（在模擬器上看到的）。 |
| Chrome 的訊息 | Chrome 會顯示一則和命令列檔案有關的訊息。那是我們的設定：它讓網頁留在 App 裡面執行，Android 就不會結束它們。 |
| 「下載連結」 | 對著指向網頁的連結，請不要使用「下載連結」（Download link）：Chrome 之後會在幾分鐘內自己關閉好幾次。有一次測試裡，大約關閉五次後就不再發生。打開 Chrome，按 Ctrl+J，再點那筆下載旁邊的 X，就會立刻停止。 |
| 視窗不見了 | 把全螢幕大小的視窗往下拉，又剛好在原來的位置放開，視窗可能會不見。打開總覽畫面，點一下它，就回來了。 |

### 聲音

| | 會發生什麼 |
|---|---|
| 鬧鐘和計時器 | 鬧鐘和計時器時間到了會顯示卡片，但沒有聲音。 |
| 其他聲音 | 鈴聲、通知音，以及使用 Android 標準播放器的 App，都沒有聲音。 |
| 麥克風 | Googlebook OS 裡沒有麥克風可用。 |
| 切換到其他 App | 這個 App 不在畫面上時，聲音會停。 |
| 兩部影片 | 如果離開 App 時有兩部影片同時在播，回來後只有一部會繼續，而且不一定是前面那一部（在模擬器上看到的）。 |

### 啟動和執行

| | 會發生什麼 |
|---|---|
| 快速設定 | 快速設定面板在收起時可能會卡住：面板不見了，但點桌面和視窗都沒有反應，工作列還能用。解決方法：關掉我們的 App（在平板最近使用的 App 裡把它滑掉），再打開一次，選你的使用者。我們只在模擬器上看到過，40 次啟動裡有一次。平板上會不會發生，還不知道。 |
| 第一次啟動 | 剛裝好後第一次啟動時，部分或全部的背景程式還開著；從第二次啟動開始就會停用。 |
| 整夜充電 | 沒有試過：關著螢幕充電一整夜。在模擬器上，Android 夜間的清理刪掉了 App 裡系統的檔案，之後就無法啟動；這個版本把這些檔案移到清理不到的地方。 |
| 多位使用者 | 這個版本停用了新增使用者和訪客模式。「設定」會因此顯示「Blocked by work policy」（被工作政策封鎖）；那是這個 App 造成的，不是你的公司。 |

### 我們停用的部分

為了加快啟動，App 停用了 Googlebook OS 的 17 個背景套件。使用者要用到其中一個時會怎樣，還沒有人試過。你可能會少了這六項：

| 套件 | 少了什麼 |
|---|---|
| Android System Intelligence | 即時字幕、翻譯畫面上的文字、建議的 App 和回覆、重點資訊、會動的桌布效果 |
| Android Switch | 從舊裝置複製 App、資料和設定，設定流程裡的也一樣 |
| AI 桌布 | 用文字描述產生桌布 |
| Health Connect | App 要求健康資料時的頁面；少了它，App 拿不到任何健康資料 |
| Ad Privacy | 「設定」裡的廣告主題頁面。App 也拿不到廣告主題 |
| Search Engine Selector | 設定流程裡選瀏覽器和搜尋引擎的問題。兩者之後都可以改 |

<details>
<summary>17 個套件的名稱</summary>

上面的六個：

- `com.google.android.as`
- `com.google.android.apps.restore`
- `com.google.android.apps.aiwallpapers`
- `com.google.android.healthconnect.controller`
- `com.google.android.adservices.api`
- `com.google.android.apps.setupwizard.searchselector`

另外十一個在背景做的事，在這個 App 裡用不到：

- `com.google.android.as.oss`
- `com.google.android.federatedcompute`
- `com.google.android.ondevicepersonalization.services`
- `com.google.android.partnersetup`
- `com.android.providers.partnerbookmarks`
- `com.android.devicelockcontroller`
- `com.google.android.desktop.repairmode`
- `com.android.devicediagnostics`
- `com.android.dynsystem`
- `com.android.traceur`
- `com.android.localtransport`

</details>

## 金鑰和密碼

**如果某樣東西不能遺失，或不能被別人看到，就不要放在 Googlebook OS 裡。**

- **裡面沒有螢幕鎖**。目前還不能設定螢幕的 PIN、圖形或密碼。「設定」會讓你輸入 PIN，看起來也像設定好了，其實什麼都沒有設定。保護桌面的是平板本身的螢幕鎖：誰能用解鎖後的平板，誰就能用這個桌面。
- **只有軟體保護**。裡面的金鑰和密碼沒有平板安全硬體的保護。主金鑰是固定的值，就寫在 Android 公開的原始碼裡。誰拿到這個 App 私人檔案的副本，誰就能讀出存在裡面的金鑰和登入資料。
- **平板上的其他 App**。Android 不讓它們讀到這些檔案。在 root 過的平板上就沒有這層保護。
- **Googlebook OS 裡的 App**。請當作它們之間沒有隔離：這個修復沒有經過獨立的第三方檢查。請只安裝你信任的 App。
- **銀行 App**，以及其他要求安全硬體的 App，可能無法使用。

## 速度

以下數字來自較早的測試版本，當時停用了 24 個背景套件（[完整名單](../docs/BENCHMARKS.zh-TW.md#平板)）。0.1.0 版停用的是 17 個，沒有參加這些測試。

[![平板上 Googlebook OS 開機後第一次啟動 Chrome，關閉和開啟我們的加速設定並排，以實際速度播放。關閉時，計時停在 42.37 秒；開啟時，網頁在 8.07 秒完成，計時到 Chrome 的訊息消失才停，是 11.51 秒](../showcase/tablet-chrome.webp)](../showcase/tablet-chrome.mp4)

左邊關閉我們的加速設定，右邊開啟，兩邊都以實際速度播放（12 月 23 日）；0 秒時的粉紅色畫面，是測試工具送出啟動指令的記號。影片選的是每一邊最接近中位數的那一次，兩次同樣接近時取較早的：關閉時的第 4 次（AA4），42.37 秒；開啟時的第 4 次（AB4），8.07 秒。畫面裡 Chrome 的訊息「Chrome is loading flags from a command-line file …」來自我們 App 的 renderer 設定，兩邊都有。到 8.07 秒，右邊的網頁已經完成，但訊息還蓋住看得到的最後幾行；計時繼續，到訊息消失才停，這一次是 11.51 秒。[影片](../showcase/tablet-chrome.mp4)

Googlebook OS 開機後第一次啟動 Chrome，從送出啟動指令到 example.com 網頁完整顯示：各啟動 12 次（第二個表格各 20 次）的中位數，在一台 Galaxy Tab S9 上測得。兩欄都是我們 App 的同一個測試版本。測試工具在 Googlebook OS 回報開機完成後約 37 秒啟動 Chrome，這時系統還在忙著完成自己的啟動。

| 12 月 23 日 | 關閉加速設定 | 開啟加速設定 |
|---|---|---|
| 網頁完成 | 42.3 秒 | **8.05 秒**，5.2 倍速（95% 信賴區間 4.9 到 6.6 倍） |
| 網頁完成，訊息也消失 | 42.3 秒 | **11.5 秒**，3.6 倍速（95% 信賴區間 3.5 到 4.0 倍） |

這則訊息由 Chrome 顯示，是我們 App 的設定引起的。開啟設定的 12 次啟動，網頁完成時它都還蓋住看得到的最後幾行。兩個倍數都只捨不入。12 月 20 日用較舊的版本測試時，每一次啟動都沒有出現這則訊息：關閉設定是 41.5 秒，開啟設定是 8.6 秒。但兩邊各只有 3 次，錄影方式也不同，而且我們自己加的一個步驟可能讓 41.5 秒變長（[詳細說明](../docs/BENCHMARKS.zh-TW.md#平板)）。

開啟設定時，這 24 個背景套件不會執行。省下的時間有一部分來自這裡：在先前的測試裡，單獨使用這項設定就讓時間大約減半。不靠這一項，其他設定也能讓啟動快很多。以下是同樣的測試，但不使用這項設定，兩邊各啟動 20 次：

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

## 原始碼和授權

- [發布頁面](https://gitlab.com/aa22396584/googlebook-anywhere/-/releases/tablet-v0.1.0)上有 App、檢查碼、我們的原始碼，以及 erofs-utils、lz4、zstd 和金鑰儲存程式的原始碼壓縮檔。
- App 的「授權條款」頁面列出所有組成部分的授權。
- 我們還沒有一次就從原始來源建置所有輸入檔；每個輸入檔都以 sha256 核對。
