# ![Googlebook Anywhere](showcase/hero.svg)

讓 Google 官方的 **Googlebook OS**（Android 17 桌面版），在原本不支援的裝置上執行。先到[網站](https://akari-sora.github.io/googlebook-anywhere/zh-TW/)看看。

[English](README.md) · **繁體中文** · [简体中文](README.zh-CN.md) · [日本語](README.ja.md)

[![在瀏覽器裡打開](showcase/button-browser.zh-TW.svg)](https://akari-sora.github.io/gbos-web/) [![安裝到電腦](showcase/button-pc.zh-TW.svg)](docs/PC.md#快速開始)

## 四種開始方式

<table>
<tr><td width="40%" valign="top">

<picture><source media="(prefers-reduced-motion: reduce)" srcset="showcase/card-web-still.webp">![Mac，Chrome 分頁裡是 Googlebook OS 的桌面，開著「設定」視窗](showcase/card-web.webp)</picture>

</td><td width="60%" valign="top">

**打開網頁**

**新增**。在 Apple M6 的 Mac 上實測

**需要**：電腦上的 Chrome、約 5 GB 可用記憶體、約 14 GB 磁碟空間（檔案 7.7 GB，瀏覽器裡短時間內最多 6 GB）

**還不能用**：網路、聲音

**對你的裝置**：瀏覽器以外都不會改變

[怎麼打開](web/README.zh-TW.md#快速開始)

</td></tr>
<tr><td width="40%" valign="top">

<picture><source media="(prefers-reduced-motion: reduce)" srcset="showcase/card-mac-still.webp">![繪製的 Mac mini，App 視窗裡是 Googlebook OS 的實際畫面，Chrome 開著 iana.org](showcase/card-mac.webp)</picture>

</td><td width="60%" valign="top">

**在 Mac 上執行**

**新增**。在一台 Mac mini M6（macOS 27.0）上實測

**需要**：Apple 晶片的 Mac、macOS 14 以上、約 35 GB 磁碟空間

**對你的裝置**：多一個資料夾，不用 sudo。用一個腳本建置 App

[怎麼建置](mac/README.zh-TW.md#快速開始)

</td></tr>
<tr><td width="40%" valign="top">

<picture><source media="(prefers-reduced-motion: reduce)" srcset="showcase/card-app-still.webp">![繪製的 Galaxy Tab S9，螢幕上是 Googlebook 桌面的實機畫面，Chrome 開著 iana.org](showcase/card-app.webp)</picture>

</td><td width="60%" valign="top">

**安裝 App**

**測試版 0.1.0**。這個安裝包目前只在模擬器上跑過；同一份原始碼的未公開測試版，在一台 Galaxy Tab S9 上實測過。請不要在裡面登入重要的帳號

**需要**：一台 Android 平板，8 GB 記憶體和 11 GB 可用空間

**還不能用**：不接鍵盤打字

**對你的裝置**：多一個 App，不用 root

[怎麼安裝](tablet/README.zh-TW.md#安裝)

</td></tr>
<tr><td width="40%" valign="top">

<picture><source media="(prefers-reduced-motion: reduce)" srcset="showcase/card-pc-still.webp">![Acer Chromebook Spin 714，從隨身碟開機，螢幕上是設定畫面](showcase/card-pc.webp)</picture>

</td><td width="60%" valign="top">

**安裝到電腦**

**已發布 v0.3.8**。先前的版本在一台 Acer Chromebook Spin 714（工程樣機）上實測過

**需要**：x86-64 電腦和隨身碟

**對你的裝置**：隨身碟會被清空，裝進內建硬碟時硬碟也會。Spin 714 還要更換韌體

**v0.3.8 修好了**：用 v0.2.0 到 v0.3.7 的 `generic-x86`、`rog-ally`、`amd-hx370` 映像的電腦，整台可能突然凍結。正在用的人請重新建置映像再更新，只跑 `git pull` 不夠。更新之前請常存檔，重要的檔案另外留一份在別的地方。[版本說明](https://gitlab.com/aa22396584/googlebook-anywhere/-/releases/v0.3.8)

[怎麼安裝](docs/PC.md#快速開始)

</td></tr>
</table>

裝置、瀏覽器視窗、Mac 的桌面和平板自己的主畫面是繪製的。上面的 Googlebook OS 畫面都是真的：實際的錄影和截圖。等待的時間已剪掉，在 Mac 上輸入 PIN 的那一段也是。

[![影片，60 秒，沒有聲音：Googlebook OS 在瀏覽器分頁、Mac、Android 平板和電腦上打開](showcase/film-poster.zh-TW.webp)](showcase/film.zh-TW.mp4)

[影片，60 秒，沒有聲音](showcase/film.zh-TW.mp4)。再次造訪時，只要檔案還在電腦的記憶體裡，瀏覽器大約 0.3 秒就顯示桌面。檔案要從磁碟讀取時，大約要 0.4 秒（在 Apple M6 上測量）。第一次啟動，在沒有其他工作的 M6 Mac 上大約要 70 秒；電腦較慢或正在忙時，會更久。

> 這不是 Google 的官方專案。repo 裡沒有 Google 復原映像裡的任何檔案：系統從 Google 的伺服器直接下載到你的電腦。
>
> **Google 對映像的條款**。Google 的[下載頁面](https://developers.google.com/googlebook)寫著：“Recovery image files are provided solely for use on your personal or organization-managed Googlebook devices and may not be disassembled, decompiled, reverse engineered, modified, or redistributed except as expressly permitted by the license terms accompanying your device.”（我們的翻譯：復原映像檔（recovery image）僅供在你個人的、或由組織管理的 Googlebook 裝置上使用；除非裝置隨附的授權條款明文允許，否則不得反組譯、反編譯、進行逆向工程、修改或再散布。）同一頁還寫明，下載和使用這套軟體須遵守 [Google 服務條款](https://policies.google.com/terms)和 [Google 隱私權政策](https://policies.google.com/privacy)。本專案不含 Google 復原映像裡的任何檔案，也沒有取得 Google 的許可。請自行閱讀條款，並判斷你是否可以這樣使用這個映像。

## 開始使用

**瀏覽器**：用 Chrome [打開頁面](https://akari-sora.github.io/gbos-web/)，選擇 Google 的檔案。目前只在 Apple M6 的 Mac 上試過。想自己建置，請看 [web/BUILD.zh-TW.md](web/BUILD.zh-TW.md)。

**Mac**：這會建置 App。

```sh
git clone https://gitlab.com/aa22396584/googlebook-anywhere.git && cd googlebook-anywhere
mac/setup.sh --download-recovery
```

**電腦**：這會建置隨身碟要用的映像。

```sh
git clone https://gitlab.com/aa22396584/googlebook-anywhere.git && cd googlebook-anywhere
install/install.sh --work ~/gbos-work
```

三者各需要一個不同的 Google 檔案，7.7 到 7.9 GB。事先要準備什麼：[瀏覽器](web/README.zh-TW.md#快速開始)、[Mac](mac/README.zh-TW.md#快速開始)、[電腦](docs/PC.md#快速開始)。

<a id="一眼看懂"></a><a id="畫面"></a><a id="現況kano-實機"></a><a id="安裝步驟"></a><a id="1-換成-uefi-韌體一次"></a><a id="2-建置映像在你的電腦上約-1030-分鐘不含-77-gb-下載"></a><a id="3-寫入隨身碟並開機"></a><a id="4-裝到-kano-的內建碟安裝碟"></a><a id="其他-x86-64-電腦實驗性v02"></a><a id="回報你的機器"></a><a id="文件"></a><a id="開發者"></a>電腦：[手冊](docs/PC.md) · [下載](https://gitlab.com/aa22396584/googlebook-anywhere/-/releases) · [版本說明](docs/RELEASE-NOTES.md) · [以前的版本](docs/RELEASE-HISTORY.md)

## 速度

| | 本專案 | 比較對象 |
|---|---|---|
| 瀏覽器：叫回存好的桌面（M6 Mac） | **0.31 秒** | 1.06 秒，[wasmdroid](https://github.com/Aditya1404Sal/wasmdroid) 的手機系統 |
| 瀏覽器：第一次啟動（沒有其他工作的 M6 Mac） | **約 70 秒** | 這一項 wasmdroid 明顯較快 |
| 平板：Googlebook OS 開機後第一次啟動 Chrome（Galaxy Tab S9） | **8.05 秒**；等 Chrome 的訊息消失是 **11.5 秒** | 關閉我們的加速設定是 42.3 秒 |
| Mac：從關機到登入畫面（M6 Mac，虛擬機 4 GB、1920x1080） | **2.75 秒** | 五項修改全部關閉是 18.06 秒 |

數字都是中位數。測量條件、範圍和每一次的結果：[docs/BENCHMARKS.zh-TW.md](docs/BENCHMARKS.zh-TW.md)。

**平板**：這些時間是用較早的測試版本測的，測試版 0.1.0 沒有參加這些測試。測試工具在 Googlebook OS 回報開機完成後約 37 秒啟動 Chrome，這時系統還在忙著完成自己的啟動。開啟加速設定時，Googlebook OS 有 24 個背景套件不會執行；0.1.0 版停用的是 17 個。省下的時間有一部分來自這裡：在先前的測試裡，單獨使用這項設定就讓時間大約減半。不靠這一項，其他設定也能讓啟動快很多。網頁完成時，Chrome 有一則因為我們 App 的設定而出現的訊息，在開啟設定的 12 次啟動裡都還蓋住看得到的最後幾行。我們不計算這則訊息；如果等到它消失，就是 11.5 秒、3.6 倍速（只捨不入）。

Googlebook OS 回報開機完成 5 分鐘後才第一次開啟 Chrome，直到頁面顯示完成：打開加速設定時，速度是關閉時的 2.6 倍（單組比較為 1.7 到 2.8 倍），關閉時 5.55 秒，打開時 2.08 秒，各 6 次的中位數，使用同一個測試版本。這時系統已經先在背景啟動過 Chrome，12 次都是如此。這些時間不能和本頁其他啟動時間相比。

## 運作方式

![示意圖：電腦、瀏覽器、Mac、平板四個模組裡，哪些來自 Google、哪些是本專案、哪些是其他開源專案、哪些是你的裝置原有的](showcase/how-it-works.zh-TW.svg)

- **電腦**：腳本把 Google 的映像改成你的機型能開機的版本，並用你自己的金鑰簽章。
- **瀏覽器**：Linux 和一顆 arm64 處理器以 WebAssembly 執行，畫面經由 WebGL 由你的顯示卡繪製。
- **Mac**：虛擬機執行 Google 的分割區，只有對應硬體的那一個重新建置；畫面由 Mac 的繪圖晶片繪製。
- **平板**：沒有虛擬機，程式直接在平板的處理器上執行。

## 安全須知

- **電腦**：寫入隨身碟會清空它；更換韌體有可能讓 Chromebook 變磚。[安全說明](docs/SAFETY.md)
- **瀏覽器**：不會上傳任何東西，做過的變更也不會保留。[安全與隱私](web/README.zh-TW.md#安全與隱私)
- **瀏覽器**：Android 的 SELinux 保護在這裡有開啟，但驗證開機沒有作用，請不要輸入重要的資料。
- **Mac**：虛擬磁碟是一般的檔案，金鑰由軟體保管；Mac 遺失時，保護它的是 FileVault。[詳細說明](mac/README.zh-TW.md#安全與隱私)
- **平板**：不用 root，也不用解鎖 bootloader。
- **平板**：請當作裡面的各個 App 之間沒有隔離，不要登入重要的帳號。[詳細說明](tablet/README.zh-TW.md#金鑰和密碼)

<a id="repo-結構"></a>
## 參與貢獻

最需要的是其他機器的測試回報。請從[參與貢獻](docs/CONTRIBUTING.md)和裡面的[適合入門的工作](docs/CONTRIBUTING.md#適合入門的工作)開始。Issue 和 merge request 請送到 [GitLab](https://gitlab.com/aa22396584/googlebook-anywhere)；[GitHub](https://github.com/akari-sora/googlebook-anywhere) 是唯讀鏡像。最近改了什麼：[CHANGELOG.md](CHANGELOG.md)。

## 授權與致謝

GPL-3.0-or-later，Copyright 2026 ImL1s（[全文](LICENSE)）；例外見 [`tools/minigbm/`](docs/PC.md#授權)、[`web/`](web/LICENSES.md) 和 [`mac/`](mac/LICENSES.md)。瀏覽器模組以 Pooya Parsa 的 [unkernel](https://github.com/pithings/unkernel) 和 Aditya Salunkhe 的 [wasmdroid](https://github.com/Aditya1404Sal/wasmdroid) 為基礎，Mac 模組以 Skylar Taylor-Barrick 的 [gbos-vm](https://github.com/skylartaylor/gbos-vm) 為基礎。

Googlebook、Android 和 Chrome 是 Google 產品的名稱。本專案與 Google 沒有關係。
