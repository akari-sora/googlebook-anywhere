# 參與貢獻

**繁體中文** | [English](CONTRIBUTING.en.md)

這個專案最缺的是**別台機器上的實測結果**。回報一台機器、回報一個問題、送一個修改，都算貢獻。

## 去哪裡回報

- issue 和 merge request 都開在 GitLab：<https://gitlab.com/aa22396584/googlebook-anywhere>。
- GitHub 上的 `akari-sora/googlebook-anywhere` 是唯讀鏡像，不收 issue；在那邊開的 pull request 不會被合併，請改到 GitLab 開 merge request。

## 適合入門的工作

下面五件事都還沒有人做。想做哪一件，請先開一個 issue 說明。

1. **在 Linux 的 Chrome 上試用瀏覽器模組**。照它的[快速開始](../web/README.zh-TW.md#快速開始)做，再回報作業系統、Chrome 版本、顯示卡，以及桌面有沒有出現。
2. **在 macOS 或 x86-64 電腦上建置瀏覽器模組**。`web/run.sh --build --check` 會建置並核對所有檔案，不需要 Google 的檔案。請回報有沒有正常結束，以及花了多少時間。
3. **測試瀏覽器模組的觸控**。功能已經實作，但還沒有人測過。需要一台有觸控螢幕、裝了 Chrome 的電腦。
4. **把 issue 範本改成中英雙語**。[`.gitlab/issue_templates/`](../.gitlab/issue_templates/) 裡的兩個檔案目前只有中文。
5. **把 [HOW-IT-WORKS.md](HOW-IT-WORKS.md) 翻譯成英文**，存成 `docs/HOW-IT-WORKS.en.md`。`tests/stick/docs-links-test.py` 會檢查兩份對不對得上。

## 目錄屬於哪個模組

| 模組 | 目錄 |
|---|---|
| 電腦 | `install/`、`base/`、`builder/`、`profiles/`、`tools/`、`tests/`（[各目錄的內容](PC.md#repo-結構)） |
| 瀏覽器 | [`web/`](../web/README.zh-TW.md)、`tests/web/` |
| Mac | [`mac/`](../mac/README.zh-TW.md)、`tests/mac/` |
| 平板 | [`tablet/`](../tablet/README.zh-TW.md)：目前只有說明頁，程式碼還不在這個 repo 裡 |
| 共用 | `docs/`、`showcase/`（圖片與影片，以及產生它們的腳本） |

## 回報一台機器或一個問題

1. 還沒裝之前，先在目標機器上用任何 live Linux 跑 `bash install/gbos-probe.sh --out gbos-probe`。它只讀 `/sys` 和 `/proc`，不碰磁碟、不讀序號。
2. Googlebook 開得起來之後，在建置用的電腦上跑 `install/gbos-report.sh`，把 `summary.md` 貼進 issue 或加為附件。
3. 開 issue 時選模板：新機器用 `new-machine`，壞掉的東西用 `bug`。

```sh
bash install/gbos-probe.sh --out gbos-probe
install/gbos-report.sh --out gbos-report
install/gbos-report.sh --adb --probe gbos-probe --out gbos-report
```

報告裡沒有機型名稱和 BIOS 版本，這兩樣請自己打。**不要**把序號、MAC、帳號、SSID 或 IP 貼進 issue；原始 log 要貼之前先自己看過一遍。報告的完整內容見 [PC 手冊](PC.md#回報你的機器)。

## 結果要怎麼寫

這個專案的文件只寫有依據的事，回報和文件修改請照同一套寫法：

- **寫清楚是哪一個映像**：profile、版本或 build 編號、日期，以及從 USB 還是內建碟開機。
- **實機和 QEMU 分開寫**。QEMU 開得到設定精靈，不代表實機能開。
- **誰測的要寫明**。維護者實測、使用者回報（附 issue 編號）、還是只有程式碼改了沒人測，三種要分開。沒測過的寫「尚未實機測試」；英文寫 `implemented, not verified on <machine>`。
- **不要從相近的硬體推論支援**。同一代 CPU、同一個主機板家族的另一個 SKU，都要各自實測才算。
- **辨識到硬體不等於功能可用**。驅動綁上了，只代表驅動綁上了。
- 失敗的結果同樣有用：哪個開機項目、停在哪個畫面、有沒有序列埠輸出。

## 送一個修改

1. 從 `main` 開分支，在 GitLab 開 merge request。
2. commit 訊息用英文寫一行，說這個 commit 讓什麼變得不一樣，例如 `fix: set the CX34 DMIC count only when GBOS_CX34_AUDIO=1`。`fix:`、`feat:`、`docs:` 前綴可加可不加。
3. 送出前跑下面的測試。CI 跑的是同一批。

```sh
shellcheck -S warning $(git ls-files '*.sh')
for f in $(git ls-files '*.py'); do python3 -m py_compile "$f"; done
tests/builder/run.sh
tests/install/run.sh
tests/install/install-sh-test.sh
tests/install/kano-check-test.sh
python3 tests/probe/probe-test.py
python3 -I tests/stick/run_make_maint_test.py
python3 -I tests/stick/docs-links-test.py
python3 -I tests/stick/website-test.py
```

測試需要 bash、python3（含 PyYAML）、busybox、mtools、zstd、lz4、lzop、erofs-utils、shellcheck、gdisk 和 openssl。完整清單和每一項測什麼，見 [PC 手冊的「測試」](PC.md#開發者)。`tests/harness/run.sh` 不能用 root 跑。CI 的容器沒有 loop 裝置，`tests/install/run.sh` 裡用假磁碟的案例要在 Linux 開發機上跑才會真的執行。

### 改到會寫磁碟的程式

`install/write-usb.sh`、`install/gbos-update.py`、`install/stick/` 底下的安裝程式都會寫磁碟，寫錯目標就是別人的資料不見。

- 每一道防呆都要有一個「拿掉它測試就會紅」的測試。`tests/update/mutate.py` 會逐一拿掉 `gbos-update.py` 列出的保護，確認自我測試真的會失敗；新增保護時，在 `mutate.py` 的 `MUTATIONS` 加一筆。
- 改了任何拒絕條件，連同拒絕測試一起改，並在 merge request 裡寫出你實際跑了哪些案例。
- 沒在實機上跑過的寫入路徑，要在說明裡明講。

### 改到安全規則

從 Android 這一側，任何東西都不能寫入 AP SPI flash、EC、Cr50、觸控／PD／retimer 韌體或 EFI 變數。動 `profiles/_safety.toml`、任何 profile 的封鎖清單或 `GBOS_EC` 之前，先讀 [SAFETY.md](SAFETY.md)。要多放行一個模組，就要先有一份稽核紀錄，說明它送不出哪些指令。

### 改文件

- 首頁（`README*.md`）、瀏覽器、Mac 和平板模組的說明（`web/README*.md`、`web/BUILD*.md`、`mac/README*.md`、`tablet/README*.md`）以及測量結果（`docs/BENCHMARKS*.md`）有英文、繁體中文、簡體中文和日文四種語言，要一起改，以英文那份為準。測量數字和條件都寫在測量結果那一頁，其他頁面只引用。少了一份，或標題、指令、圖片、表格、連結對不上，`tests/stick/docs-links-test.py` 就會失敗。
- `docs/` 底下有 `X.md`（中文）和 `X.en.md`（英文）成對的文件，兩份一起改。中文那份是依據。`tests/stick/docs-links-test.py` 會檢查兩份的標題層級和程式碼區塊對得上，也會檢查所有相對連結和標題錨點。
- [網站](https://akari-sora.github.io/googlebook-anywhere/)是用這些文件產生的：`python3 -I website/build.py OUT` 會把整個網站寫進 `OUT` 資料夾，`tests/stick/website-test.py` 會檢查結果。遇到 `website/markdown.py` 不認得的 Markdown 寫法，產生過程會停下來，並指出是哪個檔案的哪一行。
- 有些句子被測試釘住了（`tests/stick/docs-story-test.py` 等）。測試說少了哪一句，通常是那一句要留著；只有在行為真的變了的時候才去改測試。
- 目前這一版的說明在 [`docs/RELEASE-NOTES.md`](RELEASE-NOTES.md)；下一版發布前，草稿也寫在這裡。格式有嚴格規定，見[發版規則](MAINTAINING.md)。以前各版本的說明在 [`docs/RELEASE-HISTORY.md`](RELEASE-HISTORY.md)。

## 不要放進 repo 的東西

- Google 的任何檔案：recovery 映像、從映像解出來的東西、建好的映像。腳本會在使用者自己的電腦上下載並核對。
- 個人資料：序號、MAC、帳號、主機名稱、家目錄路徑。
- 二進位檔，但有兩個例外：`docs/images/` 底下的 PNG 截圖，要通過 `tools/release/png-ok.py`（不能帶文字或 EXIF 區塊）；以及 `showcase/` 底下首頁用的圖片和影片，只能是真實執行的畫面，圖說要寫明條件，不能帶中繼資料，也不能出現帳號、主機名稱、位址或私人檔案。

## 授權

這個專案以 GPL-3.0-or-later 授權，見 [LICENSE](../LICENSE)。第三方元件的聲明在 `builder/noota/THIRD-PARTY-NOTICES.txt`、`tools/mesa/NOTICES.txt` 和 `tools/minigbm/NOTICES.txt`。`showcase/` 圖片裡的文字以 SIL Open Font License 授權的字型繪製。
