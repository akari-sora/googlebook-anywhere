# Googlebook Anywhere v0.3.4

<!-- release-status: released -->

## 中文

修正用 `umask 077` 製作維護 USB 時，服務帳號無法進入 `/usr/bin` 的問題。受影響的 USB 可以開到 Linux 登入畫面，但 D-Bus 啟動失敗，NetworkManager 隨後停止，SSH 無法從網路連入。使用這一版的製碟工具重新建立受影響的 USB 即可套用修正。

製碟工具會保存來源目錄的權限。測試從實際產生的 ext4 檔案系統讀回一般目錄、私有 Wi-Fi 設定目錄與暫存目錄的權限。在 QEMU 中，修正版從乾淨的維護根目錄開機後自行取得 DHCP 位址，並通過已登記主機金鑰的 SSH 登入測試。保留資料安裝情境通過 55 項檢查。

專案首頁現在預設顯示英文，頁首可切換到完整繁體中文手冊。舊版英文網址仍可使用。新建立的原始碼封存隨附兩份手冊，重建舊標籤時沿用該版原有的檔案清單。

## English

Fixes maintenance USBs built under `umask 077`. On an affected USB, Linux reached its login prompt, but the D-Bus service account could not traverse `/usr/bin`. NetworkManager then stopped and SSH was unreachable. Rebuild an affected USB with the installer tools from this release to apply the fix.

The installer now preserves source directory permissions. The regression test reads back the modes of public system directories, private Wi-Fi configuration and temporary storage from the generated ext4 filesystem. A clean QEMU maintenance boot acquired a DHCP address and accepted an SSH login with the registered host key. The keep-data installer scenario passed all 55 checks.

The project homepage now opens in English and links to the complete Traditional Chinese guide. Existing English bookmarks still work. New source archives include both manuals, and rebuilding an older tag retains its original file list.
