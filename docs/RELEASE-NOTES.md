# Googlebook Anywhere v0.3.3

<!-- release-status: released -->

這版修正 Acer Chromebook Spin 714 KANO 的內建相機與麥克風。啟用 0023 相機 overlay 的 KANO 測試 USB 已能預覽實景、拍照、重開照片、錄影，並在睡醒後再拍。

- 修正 NV12 列距與 Android 圖形緩衝區不一致造成的影像錯位，涵蓋預覽和 JPEG 共用緩衝區、多描述元平面與錄影輸出。1924×1092 實機色條照片的上下邊界偏移從 531 像素降至 0。
- 原生 Camera 錄得約 35 秒的 1080p H.264 實景影片，1049 幀全部可解碼。外部螢幕的亮暗變化已錄得，實物連續橫移仍待補驗。一次模式切換出現逾時，後續拍攝及錄影成功。
- 修正內建麥克風的 FL、FR 聲道對應，AAudio 在 48 kHz 的兩個聲道均收到訊號。

## 維護安裝碟

修正 ext4 工具處理剛好 60 bytes 的符號連結目標。先前建立實際維護根目錄時，這類連結會在檔案系統檢查失敗。新增的邊界測試會建立真正的 ext4 映像，核對 59、60、61 bytes 三種連結內容並執行 `e2fsck -fn`。

KANO 建置時可用 `GBOS_CAMERA_OVERLAY` 選用內建相機。發行封存提供來源、建置及安裝工具。詳見 [0023 驗收紀錄](VERIFICATION-v0.3.3.md) 和[版本歷史](RELEASE-HISTORY.md)。
