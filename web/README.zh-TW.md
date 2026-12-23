# 在瀏覽器分頁裡打開 Googlebook OS

[English](README.md) · **繁體中文** · [简体中文](README.zh-CN.md) · [日本語](README.ja.md)

[![在瀏覽器裡打開](../showcase/button-browser.zh-TW.svg)](https://akari-sora.github.io/gbos-web/)

目前只在 Apple M6 的 Mac 上試過。

用你從 Google 下載的復原映像檔（recovery），在一個 Chrome 分頁裡啟動 Google 官方的 Googlebook OS（arm64 版）。不用安裝，也不用建置。這是 [Googlebook Anywhere](../README.zh-TW.md) 的一部分。目前還不能上網，也沒有聲音。

[![瀏覽器分頁裡的桌面，開著「設定」視窗](../showcase/way-web.zh-TW.webp)](../showcase/way-web.zh-TW.mp4)

## 快速開始

需要一台電腦和 Chrome、大約 5 GB 的可用記憶體，以及可用磁碟空間：檔案 7.7 GB；瀏覽器短時間內最多 6 GB，之後是 4.7 GB。

1. **向 Google 下載系統檔案**。一個檔案，[recovery.zip](https://dl.google.com/device/recovery/quartz-user/16560795/recovery.zip)，7.7 GB，直接從 Google 下載。Google 的伺服器不讓其他網頁讀取它，我們也不散布它，所以要由你自己下載一次。請先讀過 [Google 的條款](https://developers.google.com/googlebook)。
2. **在頁面上選擇檔案**。頁面只讀取一次。請用一般視窗，不要用無痕視窗。
3. **等 1 到 3 分鐘，只有第一次**。只有這個頁面的某些更新之後，才要再做一次。第一次啟動，在沒有其他工作的 M6 Mac 上大約要 70 秒；電腦較慢或正在忙時，會更久。這段時間可以去看別的分頁，準備好時，這個分頁的標題會告訴你。畫面下方出現**準備好了**之後，點擊才會有作用。[再次造訪](#再次造訪)時，只要檔案還在電腦的記憶體裡，0.3 秒就能看到桌面。檔案要從磁碟讀時，會久一點。

> 這不是 Google 的官方專案。repo 和頁面裡都沒有 Google 復原映像裡的檔案：映像由你向 Google 下載，並且只留在你的電腦上。
>
> <a id="google-terms"></a>**Google 對映像的條款**。Google 的[下載頁面](https://developers.google.com/googlebook)寫著：“Recovery image files are provided solely for use on your personal or organization-managed Googlebook devices and may not be disassembled, decompiled, reverse engineered, modified, or redistributed except as expressly permitted by the license terms accompanying your device.”（我們的翻譯：復原映像檔（recovery image）僅供在你個人的、或由組織管理的 Googlebook 裝置上使用；除非裝置隨附的授權條款明文允許，否則不得反組譯、反編譯、進行逆向工程、修改或再散布。）同一頁還寫明，下載和使用這套軟體須遵守 [Google 服務條款](https://policies.google.com/terms)和 [Google 隱私權政策](https://policies.google.com/privacy)。本專案不含 Google 復原映像裡的任何檔案，也沒有取得 Google 的許可。請自行閱讀條款，並判斷你是否可以這樣使用這個映像。

## 哪些能用，哪些還不能

| | 狀態 |
|---|---|
| 桌面、視窗、工作列 | 可以用 |
| 滑鼠 | 可以用 |
| 觸控 | 已實作，還沒有測試 |
| 「設定」和「檔案」 | [存好第二次](#second-save)之後，點下去大約 5 秒看到內容；在那之前是 14.0 秒（中位數；13.3 到 15.1 秒） |
| 鍵盤 | 可以用，一律以美式鍵盤為準；還不能輸入中文或日文 |
| 網路、聲音 | 還沒有 |
| 設定精靈 | 會略過 |
| 關閉分頁後的檔案和設定 | 不會保留 |

- **我們實測過**：在 Apple M6 的 Mac 上用 Chrome 159 開啟頁面，頁面由同一台電腦提供，recovery build 是 16560795。
- **還沒測試過**：在 Linux、Windows、其他瀏覽器或其他處理器上開啟頁面。
- **如果出現 Android 的登入畫面**（「User」、「Use as guest」），表示它的圖形服務停止後又自己恢復了。點一下 **User**，就會回到桌面。
- **Android 啟動時有兩種少見的問題**，原因都還不清楚：Android 停住不動，或是它的一個系統服務（apexd）停止，啟動因此中斷。頁面會自己重新啟動 Android：前一種是三分鐘沒有進展之後，後一種是立刻。這時畫面下方會寫：上一次啟動沒有成功，正在從頭再啟動一次。
- **換成新版本的頁面時，空間已經滿了**：如果這時瀏覽器的儲存空間完全滿了，頁面會刪除新版本不能用的舊桌面，自己準備新的桌面，並說明舊的桌面不能再用。如果空間還是不夠，或是新版本還能用那個桌面，頁面就會停下來，並告訴你空間已滿。請先在磁碟上騰出空間，再重新打開這個頁面。這是在限制瀏覽器儲存空間的情況下測試的，還沒有用真的滿了的磁碟試過。

## 速度

[![實際速度：叫回存好的桌面，再開啟「設定」和「檔案」](../showcase/browser-return.webp)](../showcase/browser-return.mp4)

再次造訪，實際速度。[影片（1080p）](../showcase/browser-return.mp4)

再次造訪時，存好的桌面 **0.31 秒**就回到畫面上，**0.54 秒**就能回應指令；這是從第二次存的桌面開始，在 Apple M6 上測得，頁面由同一台電腦提供，檔案還在記憶體裡。執行手機系統的 [wasmdroid](https://github.com/Aditya1404Sal/wasmdroid)，我們測到的是 1.06 秒和 1.45 秒。我們的第一次造訪明顯比 wasmdroid 慢。

正式網址上的頁面，在同一款晶片上單獨測過。緊接著上一次造訪，0.29 秒看到執行中的桌面，0.39 秒可以點擊；這次更新之前是 0.26 秒和 0.43 秒。檔案要從磁碟讀時，0.36 秒看到桌面，0.48 秒可以點擊；更新之前是 0.55 秒和 0.77 秒。這是先把檔案移出電腦的記憶體再測的，沒有測過真的重新開機。存好的桌面會先以一張圖片出現，只要 0.1 秒。

所有條件和每一次的結果：[docs/BENCHMARKS.zh-TW.md](../docs/BENCHMARKS.zh-TW.md#瀏覽器)。

## 再次造訪

第一次啟動只需要一次；只有這個頁面的某些更新之後，才要再做一次，那時頁面會告訴你，你的映像檔也會留著。桌面啟動好之後、你還沒操作之前，頁面就會把它存進瀏覽器，之後每次造訪都從那裡開始。

[![第一次造訪，以 10 倍速播放：頁面讀取復原映像檔、Android 啟動、桌面出現](../showcase/browser-first.webp)](../showcase/browser-first.mp4)

第一次造訪，以 10 倍速播放。[影片](../showcase/browser-first.mp4)

![再次造訪時的頁面：存好的桌面下方有一行字說明變更不會保留，旁邊是兩個刪除用的按鈕](../showcase/browser-saved.zh-TW.webp)

<a id="second-save"></a>**第二次儲存**。第一次啟動之後，Android 還有工作要完成。等它做完，頁面會再存一次，之後應用程式就會開得更快。畫面下方那行字會請你等一下，在 Apple M6 上大約兩分鐘。這段時間可以去看別的分頁，但不要點桌面；點了就會停止等待，下次造訪再試一次。

- **在桌面上做的變更不會保留**。下次造訪，還是從同一個存好的桌面開始。
- 存好的桌面沒有加密，只留在這台電腦的這個瀏覽器裡。
- 不想保留的話，取消勾選檔案選擇欄旁邊的方塊；這樣每次造訪都要花大約一分鐘啟動。
- 畫面下方的按鈕可以刪除存好的桌面，或把你的映像檔一起刪除。
- 啟動中途結束或停住時，頁面會自己重新啟動：中途結束最多重試兩次，三分鐘沒有進展則重試一次。還是不行，頁面會告訴你。
- 存好的桌面連續兩次無法啟動，或磁碟太慢而存不下來時，頁面會告訴你，並且不再儲存。按**再試一次**就會重新開始儲存。
- Chrome 更新之後，存好的桌面還是可以用：用 Chrome 159 存的，在 160 可以叫回來，反過來也可以。萬一啟動不了，頁面會從頭啟動一次，再存一個新的。
- **這個頁面的更新**，會在你還在用原本的版本時先下載好，下一次造訪就是新版本。什麼時候開始下載由 Chrome 決定：我們測試時，最快是頁面打開後 4 秒，最慢大約 1 分鐘。目前已知的限制：如果下載到一半就關掉分頁，最大的檔案，也就是核心（14 MB），下次要從頭下載。開放原始碼的磁碟映像如果有變更，也會一起先下載；如果沒能及時下載完（分頁關掉了、空間不夠，或整個更新超過 4 分鐘），第一次打開新版本時會補上缺少的部分，頁面會顯示進度。
- 瀏覽器短時間內最多需要 6 GB 的磁碟空間，之後是 4.7 GB：你的映像檔占 3.4 GB，壓縮存放的桌面最多 1.3 GB。沒有空間存第二次時，就保留第一次存的桌面。

## 運作方式

1. 頁面帶來開源的部分，共 54 MB：核心、繪圖元件、我們的開機映像和驅動程式，沒有一個來自 Google 的復原映像。
2. 頁面只讀取 Google 檔案裡需要的 2.95 GB，不必讀完 7.7 GB，再解出三個分割區（system、system_ext、product），放進瀏覽器的私有儲存空間。內容不做任何修改，只供讀取。另外從第四個分割區 system_b 保留應用程式預先編譯好的程式碼，不留大型的 AI 模型檔。
3. [unkernel](https://github.com/pithings/unkernel) 以 WebAssembly 執行 Linux 和一顆 arm64 處理器。我們的小型開機映像會啟動官方分割區裡 Android 自己的第一支程式。第一次造訪時，還會用映像自己的工具編譯 SELinux 政策，結果留在瀏覽器裡。
4. 系統裡和硬體有關的部分，來自 wasmdroid 發布版附的 LineageOS 虛擬機映像。
5. Android 的畫面經由 virglrenderer 和 WebGL 2，在你的顯示卡上繪製。
6. 第一次啟動之後，頁面會把執行中系統的記憶體和畫面資料寫進瀏覽器的儲存空間，等 Android 沒有工作要做時再存一次；下次造訪直接載入，不必重新開機。

## 安全與隱私

- 頁面只和提供它的那個位址連線。不會上傳任何東西。
- Google 的分割區和存好的桌面都放在這個瀏覽器的私有儲存空間。存好的桌面沒有加密。要刪除時，按畫面下方的按鈕即可。
- Android 的 SELinux 保護有開啟，規則裡有我們自己加的部分；Android 的驗證開機則沒有作用。不要在裡面輸入重要的資料。

## 自己建置和執行

也可以用 Docker 從原始碼建置所有元件，在自己的電腦上提供頁面。指令、選項、檔案和測試：[BUILD.zh-TW.md](BUILD.zh-TW.md)。

## 授權與致謝

這個目錄有不只一種授權，對照表在 [LICENSES.md](LICENSES.md)。我們自己寫的程式與整個 repo 相同，是 GPL-3.0-or-later：頁面、`run.sh`、`build.sh`、測速工具，以及開機映像裡我們自己的程式。控制核心與繪圖元件建置過程的兩支腳本是 GPL-2.0-or-later，因為它們屬於那兩個 GPL-2.0 作品的原始碼。衍生自 unkernel、wasmdroid、Linux 和 virglrenderer 的部分沿用原專案的授權。建置出的核心整體是 GPL-2.0-only。建置出的檔案要附上的聲明在 [NOTICES.txt](NOTICES.txt)。

這個模組以 Pooya Parsa 的 [unkernel](https://github.com/pithings/unkernel) 和 Aditya Salunkhe 的 [wasmdroid](https://github.com/Aditya1404Sal/wasmdroid) 為基礎。沒有他們的成果，就沒有這個模組。
