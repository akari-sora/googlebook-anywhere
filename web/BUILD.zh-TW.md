# 自己建置和執行瀏覽器模組

[English](BUILD.md) · **繁體中文** · [简体中文](BUILD.zh-CN.md) · [日本語](BUILD.ja.md)

從原始碼建置[瀏覽器模組](README.zh-TW.md)裡我們自己的元件，其餘的直接下載，並在自己的電腦上提供它的頁面。只想試用的話，按[模組頁面](README.zh-TW.md)上的按鈕就好，不用建置。

## 建置並啟動

需要 macOS 或 Linux、Chrome、git、curl、Node.js 24 以上，以及 Docker。可用磁碟空間：建置 15 GB、下載 1 GB、瀏覽器最多 6 GB。第一次建置，我們實測花了 26 到 40 分鐘。

建置完成後，頁面會從 Google 的復原映像檔取得需要的部分。請先看 [Google 對它的條款](README.zh-TW.md#google-terms)。

```sh
git clone https://gitlab.com/aa22396584/googlebook-anywhere.git
cd googlebook-anywhere
web/run.sh --build
```

1. 在同一台電腦的 Chrome 開啟它印出的網址。這個網址會略過設定精靈。
2. 按頁面上的按鈕。它經由你自己電腦上的伺服器向 Google 下載 2.95 GB，不必下載完整的 7.7 GB；伺服器不會留下任何內容。中斷後再按一次，會從停下的地方繼續。
3. 等第一次啟動完成，和[快速開始](README.zh-TW.md#快速開始)一樣。
4. 在終端機按 Ctrl-C 就會結束伺服器。

已經有復原映像檔，或想下載完整的檔案，請用下面其中一個指令。這時頁面會請你選擇檔案，不顯示按鈕：

```sh
web/run.sh --build --recovery <recovery.zip>
web/run.sh --build --download-recovery
```

- **我們實測過**：在 Linux（arm64）電腦上建置。
- **還沒測試過**：在 macOS 或 x86-64 電腦上建置。

## 選項

| 選項 | 作用 |
|---|---|
| `--build` | 在 Docker 容器裡從原始碼建置核心、繪圖元件和開機映像。第二次執行會沿用已經建好的檔案。 |
| `--recovery FILE` | 已經有復原映像檔時使用：核對它是不是我們測試用的那一份，之後在頁面上選擇它。 |
| `--download-recovery` | 先從 Google 把完整的檔案下載到快取（7.7 GB）。中斷後再執行一次就會接著下載。 |
| `--port N` | 改用 8498 以外的連接埠。 |
| `--check` | 把所有檔案準備好並核對，但不啟動伺服器。 |

快取放在 `~/.cache/googlebook-web`，可以用 `GBOS_WEB_CACHE` 改位置。

## 磁碟空間

- **建置**：約 15 GB。我們自己的三個元件還沒有放進任何發布版，所以要用 Docker 從原始碼建置。
- **下載**：約 1 GB，加上 `--download-recovery` 時再多 7.7 GB。按鈕取得的內容直接進入瀏覽器。用 `--recovery` 指定的檔案只會核對，不會複製。

瀏覽器需要多少空間，寫在[模組頁面](README.zh-TW.md#再次造訪)。其他版本的復原映像檔要先整個解開，最多需要 8 GB。

## 運作方式

`run.sh` 下載或建置開源的部分，依 [`inputs.tsv`](inputs.tsv) 逐一核對 SHA-256，再於 127.0.0.1 提供頁面。伺服器不回應其他位址。

頁面接下來做的事：[運作方式](README.zh-TW.md#運作方式)。

## 檔案與測試

| 路徑 | 內容 |
|---|---|
| `run.sh`、`build.sh`、`inputs.tsv` | 啟動、從原始碼建置，以及所有輸入檔和它們的 SHA-256 |
| `page/` | 頁面和它的本機伺服器 |
| `site/` | 同一個網頁，做成可以放在網址上的純檔案，不需要自己的伺服器：先執行 `build.sh vendor`，再執行 `build.sh site` |
| `kernel/` | 對 unkernel 和 Linux 的修補檔，以及建置腳本 |
| `guest/` | 我們的開機映像：第一支程式和啟動用的檔案 |
| `source/` | 建置出的檔案所用原始碼的清單，以及把它們打包成一個檔的腳本 |
| `bench/` | 測量程式、每一次的結果，以及儲存功能的測試 |
| `tools/` | 把 vendor 分割區排成正確的順序、做出放在網址上用的較小版本，並找出復原映像檔裡需要的部分 |

測試不需要網路、Docker 或瀏覽器。最後一個會在副本裡逐一拿掉各項檢查，沒有測試發現就算失敗：

```sh
bash tests/web/run-sh-test.sh
bash tests/web/source-test.sh      # Linux only
node --no-warnings tests/web/page-test.mjs
node --no-warnings tests/web/keyboard-test.mjs
node --no-warnings tests/web/site-test.mjs
node --no-warnings web/bench/snap-limit-test.mjs
node --no-warnings web/bench/snap-pack-test.mjs
python3 -I tests/web/mutate.py
```

## 建置出的檔案的原始碼

`web/build.sh source OUT` 會把這些檔案的完整原始碼打包成一個約 370 MB 的封存檔，放進資料夾 `OUT`；需要 Docker，以及 `web/` 裡沒有未提交變更的 git checkout。

我們測試過 2026 年 12 月 23 日發布的頁面所附的那個封存檔（SHA-256 `00b1ef2da6eded820acb5a71261ebbc534e5f8820a03668de38074b0d7bd8564`）：編譯器裝好之後切斷網路，只用這個封存檔建置，四個檔案（`gbos-boot.erofs`、`virgl.mjs`、`virgl.wasm`、`android.wasm`）都和發布的檔案逐位元組相同。測試用的是 arm64 的 Linux 電腦，以及 Debian 在 2026 年 12 月 23 日的編譯器套件；換成更新的 Debian 版本，結果可能會不同。還沒有在 x86-64 上試過。

所有檔案的授權在 [LICENSES.md](LICENSES.md)，建置出的檔案要附上的聲明在 [NOTICES.txt](NOTICES.txt)。
