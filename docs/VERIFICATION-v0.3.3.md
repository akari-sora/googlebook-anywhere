# v0.3.3 · KANO 相機與麥克風驗收

2026-11-27 在 Acer Chromebook Spin 714 KANO 工程機上，以 Google build 16658739、KANO 0023 相機 overlay 和保留資料的外接 USB A 槽實測。開機前後核對槽位及實際 USB 掛載。原始實拍資料保存在私人測試環境。

| 項目 | 實測結果 |
| --- | --- |
| 原生 Camera | 預覽能辨認房間，快門產生新的 1924×1092 實景 JPEG。初次近黑影像中央平均亮度為 1.3／255，現場調整後為 72.2／255。起初偏黑的確切物理原因未獨立分離。 |
| 錄影 | 1920×1080 H.264 實景影片長約 35 秒，1049 幀全部解碼，影格時間沒有倒退。另一段影片記錄了受控的外部螢幕暗、亮、暗變化。 |
| 重開與睡醒 | 關閉 Camera 回桌面後重新啟動。模擬闔蓋 45 秒，核心記錄 s2idle 進入與退出，睡醒後 boot ID 和 USB 掛載一致。再次拍得實景 JPEG，由相機縮圖在原生相簿開啟。 |
| 內建麥克風 | 已核對輸入埠為內建麥克風。AAudio 以 48 kHz 取得 96,000 幀雙聲道資料，共 187,933 個非零樣本。 |
| 待補驗 | 尚缺實體物件在同段影片中連續橫移的證據。切換模式時曾發生一次相機逾時，後續拍攝成功。此輪未量測電池待機耗電。 |

2026-12-02 重新分析上述原生 Camera 儲存的影片。44.1 kHz 單聲道 AAC 音軌完整解碼得到 1,542,144 個 PCM16 樣本，其中 1,538,645 個非零。全段 RMS 為 −41.67 dBFS，峰值 −20.00 dBFS，34 個完整秒的 RMS 均高於 −60 dBFS。內建輸入路徑由上列 AAudio 測試核對，語音清晰度仍待實聽。

## 寫入前的軟體測試

在 Linux x86-64 依[相機建置說明](../builder/camera/README.md)準備 Android NDK 與主機工具。執行 `bash builder/camera/build-libcamera.sh /absolute/camera-work` 產生 overlay，在 KANO 建置環境設定 `GBOS_CAMERA_OVERLAY=/absolute/camera-work/out/vendor`，並保留 `out/SHA256SUMS`。

KANO 在 1924×1092 解析度使用 1984 bytes 的 NV12 列距。舊版 CPU 影像處理算出 1928 bytes，0023 修正為 1984。1920×1080 對照組在兩版皆正常。實機色條照片的上下邊界偏移由 531 像素降為 0。合成 Bayer 暗場、亮區位移、彩色場景與色彩校正開關可於 Linux 主機預驗。

若已有同一份 0023 patched libcamera 的 Linux 主機建置，請確認 `config.h` 中 `HAVE_SOFTISP_LIBYUV=1`，並使用該建置所對應的 host libyuv 靜態庫。以下入口使用合成資料驗證 NV12、JPEG 和錯誤輸入。

```sh
python3 tests/builder/camera-softisp-frame-test.py \
  --source "$GBOS_CAMERA_HOST_SOURCE" \
  --build "$GBOS_CAMERA_HOST_BUILD" \
  --libyuv-library "$GBOS_CAMERA_HOST_LIBYUV"
```

將三個變數設為絕對路徑並匯出後，`bash tests/builder/run.sh` 也會執行這項回歸。感測器、實體 DMA 與睡醒後的拍攝仍須在 KANO 驗收。

## 維護檔案系統

在 Linux 上執行 `python3 tests/stick/ext4-symlink-test.py`，可重現剛好 60 bytes 的連結邊界。此測試也由 `bash tests/stick/make-maint-test.sh` 執行。模擬檔案系統與內建 SSD 的實際更新各自記錄。

## 重複實機驗收

1. 核對開機槽位、boot ID，以及 root、vendor、data 的實際媒體來源。
2. 打開鏡頭遮罩，對準有光且可辨識的物體，啟動原生 Camera。拍照、錄影，讓有鮮明邊界的物體橫過鏡頭，回看片段。
3. 在各次快門前記錄裝置時間和目前使用者，只接受該次新建、已完成寫入且可解碼的媒體。從相機縮圖重開新照片。
4. 記錄睡眠前 boot ID，闔蓋再開蓋，核對睡眠進出及相同 boot ID。重新拍照並檢視內容，以已辨識的內建麥克風輸入埠量測雙聲道訊號。

上述硬體證據來自測試 USB。內建碟保留資料更新另依[升級流程](UPGRADE.md)驗證。
