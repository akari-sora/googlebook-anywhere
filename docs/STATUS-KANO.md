# KANO 硬體狀態（Acer Chromebook Spin 714，CP714-1WN／CP714-2WN，brya／kano）

## December 2–3, 2026 · KANO 0023 on the internal SSD

The Acer Spin 714 engineering sample booted its existing Android account from internal slot A after a keep-data update. The old B kernel, initrd and boot options were retained on both boot menus. All 29 protected ranges matched their pre-update values. Android reported boot completion, six EROFS mounts, the registered internal boot GUID and the same vbmeta digest as the independent disk readback. The default boot did not expose the bootloader lock state.

Stock Camera saved a 1924×1092 JPEG that reopened in the gallery. Its 79.19-second 1920×1080 H.264 video decoded to 2,376 frames. The original 44.1 kHz mono AAC track contained 3,477,863 nonzero samples in 3,490,269 decoded samples, and every full second had signal above −60 dBFS. Device-side and archive hashes matched. Android then slept for 45 seconds and saved another JPEG on the same boot. The November USB trial below separately measured s2idle.

**2026-12-02 至 12-03 · 內建 SSD。** 0023 已從內建 A 槽啟動並登入既有帳戶，舊 B 與 29 個受保護範圍均通過獨立讀回。原生相機拍得 1924×1092 JPEG，79.19 秒的 1080p 錄影完整解出 2,376 幀，79 個完整秒都有 AAC 音訊。Android 休眠 45 秒後同一次開機再拍成功。色彩、可辨識物件的連續橫向移動，以及模式切換的重複測試仍待完成。

**2026-11-27 · 0023 測試 USB。** 原生 Camera 的實景預覽、JPEG、相簿重開、1080p 錄影與睡醒再拍已通過，內建麥克風雙聲道實測有訊號。一次模式切換逾時與連續實物橫移仍須追蹤。詳見 [0023 實機驗收紀錄](VERIFICATION-v0.3.3.md)。

本輪成果、剩餘目標與完成標準：[KANO 日常使用與共用 USB](KANO-REMAINING-GOALS.md)。v0.3.1 的來源檢查、候選映像與未完成實機驗收見 [驗收紀錄](VERIFICATION-v0.3.1.md)；以下各項保留原測試日期與映像範圍。

**2026-11-21 實測紀錄**　KANO 透過系統電源選單正常關機，外部鏡頭確認選中 Power off，嵌入式控制器（EC）隨後穩定回報 G3。兩支實體 USB 都在寫入主機上以唯讀方式辨識。逐位元組比對 `EFI-SYSTEM` 和 `vbmeta_a`，一支符合 0014，另一支符合 0015。0015 的主、備 GPT 均通過檢查，整碟 61,991,813,120 bytes 讀回後與預期內容完全相符。改作維護用途前，兩支各有 30 個分割區，以及一般和序列除錯兩個開機選項。

原 0014 USB 已做整碟備份，解壓備份後的位元組數與雜湊均與原碟相符。該支 USB 隨後暫作維護碟，保留單一維護開機項。維護映像 31,029,460,992 bytes 已寫入並讀回比對，主備 GPT、EFI、XBOOTLDR 與維護根分割區也已獨立核對。0015 繼續保存在另一支 USB。

KANO 已從維護 USB 的根分割區開機。唯讀比對內建 SSD 與已驗證的 0015 測試碟，兩者各有 31 個磁碟及分割區識別碼，沒有重複。維護系統隨後正常關機，串列記錄顯示 Power down，EC 多次回報 G3。之後已選取 0015 測試 USB 的序列除錯開機項。Linux 在該次開機中讀出預期 USB 序號，Android 成功掛載系統、vendor 與資料區，並回報開機完成。連上 Wi-Fi 後，首次設定顯示 2.96 GB 的官方系統更新。同次開機的串列紀錄確認 init 已執行防 OTA 規則，Google Play 服務隨後回報找不到更新服務。2026-11-21 15:44（台北時間）選擇 Update device 的 Next 後，畫面顯示 Your system is up to date；手動 Check for update 完成後顯示最後成功檢查時間為 3:45 PM，仍顯示相同訊息。Back 返回 2.96 GB 提示，再選 Next 又回到相同的已是最新版本頁。畫面顯示 Android 17 `CL3B.260622.276.R4`、安全性修補 2026-10-01；識別碼與原始 0015 映像保留的 `functional-serial.log` 中獨立找到的識別碼相符。觀察期間 UART 未見重新開機、更新引擎啟動、切換 slot 或安裝完成事件，也沒有 2.96 GB 已下載的證據；這與舊版 CX34 回報的下載後循環不同，尚不能證明更新已安裝。詳見[強制更新紀錄](TROUBLESHOOTING.md)。

**2026-11-21 0015 相機續測：** 已到桌面；目前保留資料的 0D4E USB 經 `RUNTIME_USB_MAPPING_PASS` 綁定實際開機媒體，實讀 `ro.boot.slot_suffix=_b`，root／vendor／data 均在該 USB。原生 Camera（`com.google.android.desktop.camera/.main.Image`）列出一台一般相機，但預覽黑屏；快門取得焦點後按 Enter，查詢目前使用者在測試時段新增的 MediaStore 圖片沒有結果。同次開機 crash buffer 顯示 `CameraDevice::processCaptureRequest` → `Camera3RequestDescriptor` 建構子 → `clone_camera_metadata` → `append_camera_metadata`，目的 metadata 驗證時中止。沒有預覽與照片，因此動態畫面及拍照後重開未驗證。0015 slot b 經 EC 模擬闔蓋 45 秒再開蓋，核心記錄 s2idle 進入與退出，醒後 boot ID 與 slot 不變；原生 Camera 仍黑屏，查詢時最近一次 suspend exit 後 provider 重複記錄三次相同的 append assertion。測試接著交流電，不能推論電池待機耗電。0016 HAL 已編譯，Android 17 catalog 的 348 個標準 tag 與出貨目標相符，235 個舊 ID／型別不變；實際出錯的 tag 尚未確認。0016 簽署映像已完成整檔獨立讀回，映像內的 8 個相機檔案、開機設定與 10 個 AVB 描述子均已核對。映像 SHA-256 為 `5dd2dca99913dce82a8b94872570ddeb66c5d40444b2e3393336c822ddab614e`。以原 0014 整碟備份製作的保留資料版也已完成檔案驗證：0016 在 B 槽，舊 A 槽與資料分割區均已獨立比對。0016 尚待實機拍攝。

**2026-11-21 0015 音訊與省電續測：** 已安裝於 user 10 的簽章測試 App 經 APK 核對，測試後臨時麥克風權限已恢復；slot b 收音 432,000 個樣本全為零（含 3 秒 1 kHz 音），內建路由且未靜音或被消音，喇叭播放位置前進 144,000 個樣本。核心使用 `sof-adl-max98373-nau8825.tplg`，並回報缺少 NHLT／NHLT 中 0 個 DMIC；這只是相關線索，PCM 99 與 1 狀態無法讀取。另一次 EC 闔蓋 90 秒再開蓋的同次開機 s2idle 測試，CPU LPIT 增加 88.971439 秒、system LPIT 增加 0；取樣間隔 204.506 秒含重新連線，不能將全部增量歸因於闔蓋期間。測試接交流電，不能推論電池放電。

**2026-11-09 當時收尾快照：** 實機仍使用 0014 測試 USB，0015 尚未寫入。新一輪音訊探針已安裝，但尚未開始播放或錄音，後續診斷連線未能可靠完成；其中一次 USB 身分查詢已輸出正確結果，程序仍逾時，確切原因未定，不能直接歸因於睡眠。失敗操作已完成獨立核對與收尾，測試 App 的當前狀態及音訊結果仍為 UNKNOWN，不記為已解除安裝或音訊通過。後續診斷關機在實際送出關機命令前停止，該失敗操作亦已獨立收尾；最後的畫面操作已完成，但尚未確認關機。下一步須從系統介面正常關機並獨立確認 OFF，才能換碟寫入 0015。相機、聲音、睡眠省電及資料保留的實機驗收仍未完成。

2026-11-09：0014 測試 USB 已完成寫入與獨立完整讀回；實機未輸入 PIN，從空白 PIN 頁選 Skip、Skip anyway 後到達桌面，無線診斷連線及執行期 USB 開機身分已獨立核對。相機可辨識並開啟，但預覽仍黑；本次記錄顯示串流驗證已通過，後續 CPU 影像處理器因收到兩條輸出串流而拒絕（`Unsupported number of output streams: 2`），`configureStreams` 仍回傳 `-22`。預覽／拍照未通過；音訊、睡眠省電與資料保留尚未新增通過結果。0015 多串流修正已完成來源測試、Android NDK 編譯及完整映像建置；52 項映像檢查、292 個 APK／APEX 對齊檢查、完整映像獨立讀回、8 個成品相機檔案與 ADB 腳本核對均通過。開機設定、擁有者 AVB 簽章及 10 個分割區描述子也已獨立核對，故意破壞的暫存副本遭拒絕且已清除；原映像未變。0015 尚未寫入測試 USB，預覽、拍照與睡醒恢復仍待實機驗證；QEMU 無 GPU，完整 framework 開機與 system_server 穩定性未執行。映像 SHA-256 為 `46ed651ce6a1d2ffbac46fd4759b066fa7a7447fffd504673cd13c2468ef7a37`。

闔蓋測試後診斷連線的 TLS 驗證曾失敗；經無線除錯配對後連線恢復，並獨立確認仍為同次開機及原測試 USB。連線失敗的根因仍未確定，睡醒後能否持續自動重連也尚未驗證。0013 相機仍為黑畫面；新記錄顯示兩個 1280×720 NV12 串流及一個 1924×1092 JPEG 串流，驗證回報 `Adjusted` 後以 `-22` 拒絕。來源檢查顯示未指定的 buffer 數被預設時會導致 `Adjusted`，但尚未證明實機只有這一項調整。0014 Android HAL 修正映像已建置完成，52 項離線檢查、292 個 APK／APEX 對齊檢查，以及映像、相機產物和 AVB 獨立讀回均通過；AVB 已核對 10 個分割區描述子、擁有者公鑰及清理結果。0014 已經略過 PIN 到達桌面，執行期 USB 與開機身分均已獨立核對。實機串流驗證已通過，但後續 CPU 影像處理器不支援兩條輸出串流，預覽仍黑、拍照未通過；QEMU 沒有 GPU，完整 framework 開機及 system_server 穩定性兩項仍為未執行。

2026-11-08：0012 測試 USB 已在 KANO 開機。首次設定未輸入或建立 PIN，從空白 PIN 頁選 Skip、Skip anyway 後到達桌面；當次 USB 與開機身分已獨立核對；機型顯示 Acer Chromebook Spin 714，已透過 Wi-Fi 診斷連線與鍵盤完成操作。一般 Not now 路徑尚未確認修復，憑證狀態尚待核對。

0012 相機服務顯示 0 個裝置：OV2740／IPU6 已載入，但初始化缺少影格時長，回傳 `-22`。已看到 5 個 subdevice 節點，shell 讀取遭權限拒絕，感測器時序仍未知。0013 修正候選已通過來源測試及 Android NDK 建置；完整映像建置完成（IMAGE_OK），完整映像獨立讀回通過，成品 8 個相機檔案、選擇設定及 CIL 規則檢查通過。開機設定綁定、擁有者 AVB 簽章及 10 個分割區描述子已通過驗證與獨立讀回，故意破壞的暫存副本遭拒絕且已清除；0013 測試 USB 已完成寫入、獨立完整讀回及媒體驗收，並已在 KANO 開機進入桌面；相機預覽與拍照尚未通過。測試媒體反覆出現 USB 連線重設，原因尚未釐清；即使單次位元組比對成功，也不能單憑這次結果認定媒體穩定。

先前錄音樣本全為零，收音未通過，喇叭尚未聽測。先前四次闔蓋測試在關蓋前停止。0013 新一輪已核對執行期身分，EC 關蓋事件命令回傳 0，EC 回報關閉，但回覆混入額外訊息而遭解析器拒絕；恢復開蓋事件命令回傳 0，EC 已確認開啟。該次 300 秒等待未執行，失敗動作已獨立收束為 UNKNOWN。後續 0013 重測中，關蓋命令回傳 0、EC 確認關閉，經約 305.7 秒後開蓋命令回傳 0、EC 確認開啟；開蓋後無線除錯連接埠改變，原測試未取得睡醒後的計數器；重新發現連接埠並連線後，已獨立核對同次開機與原測試 USB，這次不需重新配對。前後取樣相隔約 25 分 40 秒，後續取得同次開機讀值：system LPIT 前後均為 0，CPU LPIT 由 55,185,734 增至 354,780,556；不能把整段增量歸因於約 5 分鐘的闔蓋期間，也不能判定整機 S0ix 通過。後讀顯示 Awake，最近睡眠原因為 lid_switch、喚醒原因代碼為 9；兩次取樣均接上電源、電量 95%，不能推定拔電待機耗電。睡眠省電及資料保留尚未新增實機通過結果。

2026-11-08 先前的 0011 結果：已完成空白 PIN 略過並進入桌面；一般 Not now 仍會返回頭像頁。當次 AP 記錄已定位相機初始化失敗分支：NV12 帶入 `RAW/Linear/Rec601/Full`，遭要求 sYCC 的處理程式拒絕。`0012` 修正已建入新測試映像，52 項映像檢查、292 個 APK／APEX 對齊檢查及完整獨立讀回均通過；映像內的 8 個相機檔案、選擇設定、CIL 規則、最終 ADB 腳本、開機設定綁定、擁有者 AVB 簽章及 10 個分割區描述子也已核對。刻意損壞的暫存副本遭拒絕，原始映像未變，建置金鑰暫存已清除。映像 SHA-256 為 `193d731584ca43fd60e08adf3798e98f0c4b1d36694f0ccd9822bf4ce193f413`。0012 已完成測試 USB 寫入與獨立讀回；預覽與拍照仍未實機驗收。0011 當次設定完成與裝置佈建旗標已讀回；一般診斷帳號讀取兩個指定錯誤檔時遭權限拒絕，原自動診斷逾時的確切設定項仍未知。來源已補上不含原始錯誤內容的固定步驟與回傳碼標記，8 項本機回歸測試通過；新版記錄已在 0012 映像內與來源及其建置轉換逐位元組核對；該新版記錄的實機結果仍待確認。音訊、闔蓋省電與資料保留尚未新增通過結果。

2026-11-07 續測：相機初始化的分階段錯誤記錄（`0010` 診斷變更）已完成 Android NDK 編譯，新診斷映像也已建置完成。51 項映像檢查、292 個 APK／APEX 對齊檢查、完整映像雜湊與獨立讀回均通過；另已核對映像內的 8 個相機檔案、選擇設定、CIL 規則存在、開機設定綁定，以及擁有者公鑰對應的 AVB 簽章與 10 個分割區描述子。刻意損壞的暫存副本遭拒絕，原始映像保持不變，建置金鑰副本與檢查暫存已確認清除。映像 SHA-256 為 `708ffd99b6418ef9fba30d6503308ebf8dcf2f7db2bc4988f95db1491f66ca9d`。該映像已寫入測試 USB，寫入與獨立讀回程序均以 0 結束；實機已到桌面。AP 診斷記錄出現 `configure-stream` 回傳 `-22`，涉及 NV12、320×240 格式；這是目前的失敗線索，尚不能據此確定根因。相機預覽與拍照尚未通過驗收。當次執行期 USB 身分與開機 ID 已獨立核對；之後兩次唯讀診斷的前後開機 ID 與 USB 分割區識別均一致。實際載入的權限政策仍未驗證。本輪未輸入 PIN，依序從空白 PIN 頁選 Skip、Skip anyway，經 Google 服務及 AI 介紹後於 15:19 到達桌面；設定頁名稱顯示 Acer Chromebook Spin 714。一般 Not now 路徑並未因此證明修復。經設定頁開啟無線除錯後，診斷連線已恢復；實讀 `sys.boot_completed=1`、設定完成與全域佈建旗標均為 1。0010 已包含 `3034972` 的 Binder 標準輸入／輸出管線修正，且實機腳本內容已讀回確認；但開機記錄顯示自動診斷服務在約 20 秒後以 124 逾時退出，尚未解決自動連線。相機 provider 與啟動設定可讀，這次有界 logcat 查詢未取得相機初始化記錄，不能據此排除錯誤分支。後續 `0011` 僅增加失敗時的格式、色彩空間與配置記錄；來源測試與 Android NDK 編譯已通過，8 個產物及三個來源檔案已獨立核對；原建置外層驗證曾因檢查錯誤的函式庫而回傳失敗，已釐清並完成既有產物讀回。0011 第一版整體映像在 QEMU 原樣開機鏈的資料區寫入檢查失敗。改用較快儲存裝置並保留兩輪各 600 秒的完整檢查後，第二版通過全部 51 項，原樣開機鏈寫入約 40 MiB 測試資料。完整映像雜湊、建置紀錄、8 個成品相機檔案、ADB 重試腳本、開機設定綁定、擁有者 AVB 簽章及 10 個分割區描述子均已獨立核對；映像 SHA-256 為 `f2eb450b2178bf049117f1a3c4264537e930c94a4bb9e595280504e4a7f4f2f1`。2026-11-08 已在建置主機重寫同一支測試 USB；寫入器已完成全碟讀回比對與 GPT 檢查，整體製碟程序、獨立完整讀回及接受檢查均以 0 結束，啟動媒體資料也已備妥並讀回核對；0011 已於 11 月 8 日 10:40 到達桌面；本次仍未輸入 PIN，使用空白 PIN 頁的 Skip、Skip anyway 完成設定。一般 Not now 路徑則實測返回頭像頁。本次執行期 USB 掛載身分與開機身分已獨立核對；憑證狀態仍待核對。這仍是診斷版本，相機尚未修復。自動診斷設定已加入僅針對 124 逾時的一次重試及逐項記錄，其他失敗仍停止；此修正已建入 0011 映像，但本次 AP 記錄顯示服務仍於約 40 秒後以 124 退出；確切逾時的設定項目待讀取逐項診斷。

2026-11-07 新 USB 的音訊探針已實際完成播放與錄音：播放端寫入與播放位置均為 144,000 個樣本，路由為內建喇叭且未靜音；錄音取得 432,000 個樣本，內建麥克風路由及錄音狀態持續有效，未回報靜音或被系統消音，但所有樣本均為零。這是收音未通過的實測結果，尚不能判定硬體故障，也不證明喇叭有可聽聲音。下一步查當次音訊路由、PCM 與麥克風控制值，不能重複同一個零訊號測試就當成進展。測試 App 已停止並解除安裝，結果已獨立核對；臨時保持喚醒設定也已恢復原值 0，實讀 mStayOn=false。 後續唯讀聲卡查詢遭系統權限拒絕，未取得 PCM 結果，沒有新增硬體故障證據。0010 測試系統已正常關機，並完成獨立關機確認；0011 測試 USB 已完成製作、全碟讀回比對、GPT 檢查與獨立完整讀回，接受檢查也已通過；0011 已到桌面，本次執行期 USB 身分已核對，音訊診斷仍待完成。相機、音訊、睡眠省電及資料保留的待驗項目保持開放；下列 11 月 6 日結果只適用當次候選，不可套用至新的 0010 測試 USB。

2026-11-06 相機修正候選：測試 USB 已寫入並通過獨立完整讀回，實機選定 USB 開機後完成首次設定。鍵盤操作後續恢復，平板模式硬體訊號也已解除；原因未確認。當次未輸入 PIN，依序選擇 PIN、空白 PIN 頁的 Skip、Skip anyway，進入 Google 服務並到達桌面；一般 Not now 路徑的舊問題不代表已修復。設定頁的 Model 與裝置名稱均顯示 Acer Chromebook Spin 714。相機 App 黑畫面，短暫顯示 Loading 後仍黑；記錄顯示可用相機為 0、HAL 初始化失敗，預覽／拍照未通過，原因仍在查證。診斷連線啟動曾遇到 Binder `EACCES`；標準輸入輸出改經管線的來源修正尚未建入 11 月 6 日該次 USB 或實機驗證。同日透過設定頁開啟無線除錯後已恢復診斷連線；當次開機的 USB 身分、root／vendor／data 掛載讀值與開機快照核對通過，這不證明歷史寫入或資料保留。資料檔案系統實讀 42,919,243,776 bytes（約 40 GiB）。相機服務再次確認 0 個裝置；shell 讀取相機函式庫遭權限拒絕，不能據此判定檔案不存在或已核對載入版本。音訊裝置與服務已列舉，實際播放／收音及睡眠省電仍待驗證，不能沿用下方舊映像的通過結果。

2026-11-02 晚間 USB 候選補測（R4，16658739 + drain）：同一台 KANO 已從候選 USB 進入桌面，並通過當次執行期 USB 掛載身分核對。新背光驅動的手動快捷鍵實測為 Android 等級 `0→1→0`、EC PWM `0→3→0%`。21:06 完成一輪自然閒置入睡、鍵盤喚醒及恢復測試：入睡 PWM 為 0%，喚醒恢復等級 1／PWM 3%，最後調回 0%；成對電源狀態與同次 USB 開機身分一致。本輪在喚醒後重建診斷連線再讀取；先前逾時的底層原因未確定。這些結果涵蓋低亮度控制與一次完整週期，反覆循環、S0ix 和待機耗電尚未通過。相機服務列出 0 台；音訊與藍牙服務已啟動，播放、收音與配對未驗證。候選還有 ASUS 機型名稱沿用及測試資料分割區僅約 4 GB、使用率 95% 的問題。這次未將候選安裝到內建磁碟，也未改變預設 profile。

2026-11-02 早間內建系統基線（16658739 + drain）：閒置入睡後鍵盤背光仍亮，Android 要求亮度 0，但實際 PWM 維持 50%；正常冷開機後相同。長時間熄屏後按鍵喚醒可恢復登入畫面與網路讀取，沒有重開機；喚醒後系統 LPIT 累積仍為 0。另一次同次開機的 45 秒模擬闔蓋測試，elapsed time 與 uptime 的增量差約 41.1 秒，CPU LPIT 增加約 41.4 秒，system LPIT 仍為 0；支持有睡眠活動，但尚無整機 S0ix 或電池待機耗電通過證據。核心 suspend success／fail 計數無權讀取，記為 UNREAD。`dumpsys sensorservice` 回報 `No Sensors on the device`，當時 Android 沒有可用感測器；此結果本身不能判定哪些感測器在硬體上不存在。該基線不含晚間 USB 候選的新背光驅動。

2026-10-29：KANO 已由 16452207 slot a keep-data 更新至 16658739 slot b；套件清單、帳號數、設定、鎖定狀態與主要使用者檔名比對相同，檔案內容及逐項 App 資料／登入有效性未驗證。`update_engine` 在 uptime 65 分鐘時 stopped；timeout 入睡後約 33 分鐘沒有螢幕自行喚醒，之後鍵盤喚醒成功。16658739 與 drain 仍須選用；此候選的 S0ix、真實電源鍵、闔蓋／開蓋、音訊及成功更新後退回均未驗證。詳見 [驗收紀錄](VERIFICATION-v0.3.0.md)。實驗性 `GBOS_EC=drain` 在休眠失敗恢復時可能重設 AP 並造成資料遺失；見 [安全說明](SAFETY.md)。

2026-10-22 軟體驗收更新：v0.2.3 的 CI、韌體檢查與突變測試結果見 [軟體驗收紀錄](VERIFICATION-v0.2.3.md)。該輪沒有新增 KANO 實機開機或硬體測試；下方仍保留原實機紀錄的日期與範圍，不代表 16658739 的重新驗證。

驗證日期 2026-10-12。**目前唯一在實機上驗證過的是一台 Alder Lake-P K0 工程樣機**（CPU Core i7-1260P，CPUID `06-9a-02`，iGPU PCI ID `8086:46a6`，ChromeOS CBI SKU `131073`；`131073` 是 CBI SKU，不是 CPU 型號），Googlebook 裝在內建 NVMe（SAMSUNG MZVLQ128HCHQ）。
下方功能表保留各日期及映像的歷史實測，不代表目前 0014 候選均已通過；各項證據與適用映像見最右欄，用到的工具在 `tools/harness/`。

## KANO 主機板家族型號表（CP714-1WN 與 CP714-2WN）

Acer Chromebook Spin 714 的 12 代（`CP714-1WN`）與 13 代（`CP714-2WN`，ChromeOS 行銷代號 `Zydron`）共用同一張 `KANO` 主機板與 `Google_Kano.*` 韌體（見 coreboot `src/mainboard/google/brya/variants/kano/Kconfig.name` 與 MrChromebox 支援表）。v0.2.0 以前的 `profiles/kano/profile.toml` 只寫了驗證機的單一內顯 ID `xe.force_probe=46a6` 與 ADL SOF 韌體，導致其他 CPU 型號開機沒有畫面、13 代型號沒有聲音。

目前 `profiles/kano/profile.toml` 的 `xe.force_probe` 列 12 個內顯 PCI ID（12 代 ADL-P/U 與 13 代 RPL-U，含單通道記憶體變體），`46a6` 在第一個，不使用萬用字元 `*`。7 個對到零售 KANO SKU；5 個（`46a3`、`46b2`、`a721`、`a7ac`、`a7ad`）是平台候選（ADL-P/RPL-U 巨集成員），KANO 對照未確認，見 docs/COMPATIBILITY.md。零售對照寫在本頁與 docs/COMPATIBILITY.md（Acer 零售型號與 coreboot 的 KANO 清單）。這 12 個都在核心 `adl_p_desc` 裡（`drivers/gpu/drm/xe/xe_pci.c:366-369` 把 `INTEL_ADLP_IDS`、`INTEL_RPLU_IDS`、`INTEL_RPLP_IDS` 綁上去；`#define` 從 `include/drm/intel/pciids.h:669`、`:709`、`:717` 開始）。沒有 SKU 列的 ADL-P ID、ADL-N、RPL-S，以及 RPL-P 的 `a720`／`a7a0`／`a7a8`／`a7aa`／`a7ab`，都不在名單裡。13 代另補 `intel/sof/community/sof-rpl.ri` 與 `intel/sof-tplg/sof-rpl-max98373-nau8825.tplg`。

有零售型號的 CPU 與「coreboot 有列、零售對應未確認」的候選分開寫。iGPU 欄只寫該列自己的 ID。

| 機型／子型號（SKU） | CPU（微架構／CPUID） | 內顯 PCI ID（`8086:xxxx`） | 音效韌體與拓樸 | 預期狀態 |
|---|---|---|---|---|
| **CP714-1WN（開發驗證機）** | Alder Lake-P K0 工程樣機，Core i7-1260P（`06-9a-02`）；CBI SKU `131073` | `46a6` | `sof-adl.ri` + `sof-adl-max98373-nau8825.tplg` | **已實機驗證（verified）**（注意：工程樣機不可刷公開韌體） |
| **CP714-1WN-34BQ / 38M1 / 35M7 / 37H0**（12 代 i3 零售） | Core i3-1215U（Alder Lake-U，`06-9a-04`） | `46b3`（平台候選 `46a3`、`46b2`，KANO 對照未確認） | `sof-adl.ri` + `sof-adl-max98373-nau8825.tplg` | **應可用，尚未實機測試 (should work, untested)** |
| **CP714-1WN-53M9 / 574L / 52HT / 552D**（12 代 i5 零售） | Core i5-1235U（Alder Lake-U，`06-9a-04`） | `46a8`（單通道 `4628`） | `sof-adl.ri` + `sof-adl-max98373-nau8825.tplg` | **應可用，尚未實機測試 (should work, untested)** |
| **CP714-1WN-76B7 / 73F4 / 763T / 74F8 / 7988**（12 代 i7 零售；`7988` 為 2560×1600 WQXGA） | Core i7-1260P（Alder Lake-P，`06-9a-03`） | `46a6`（單通道 `4626`） | `sof-adl.ri` + `sof-adl-max98373-nau8825.tplg` | **應可用，尚未實機測試 (should work, untested)** |
| **coreboot 有列、零售出貨未確認**（無公開 MPN 對到這些 CPU） | Core i5-1240P、Core i7-1280P（Alder Lake-P）；Core i7-1255U（Alder Lake-U） | i5-1240P／i7-1280P：`46a6`（單通道 `4626`）；i7-1255U：`46a8`（單通道 `4628`） | `sof-adl.ri` + `sof-adl-max98373-nau8825.tplg` | **應可用，尚未實機測試 (should work, untested)** |
| **CP714-2W-356B / CP714-2WN-320J / 3184**（13 代 i3 零售，Zydron / KANO） | Core i3-1315U（Raptor Lake-U，`06-ba`） | `a7a9`（平台候選 `a7ac`、`a7ad`，KANO 對照未確認；`INTEL_RPLU_IDS`） | `sof-rpl.ri` + `sof-rpl-max98373-nau8825.tplg` | **應可用，尚未實機測試 (should work, untested)** |
| **CP714-2W-56B2 / CP714-2WN-5596 / 5806 / 56B6**（13 代 i5 零售，Zydron / KANO） | Core i5-1335U / i5-1345U（Raptor Lake-U，`06-ba`） | `a7a1`（平台候選 `a721`，KANO 對照未確認；`INTEL_RPLU_IDS`，不是 `INTEL_RPLP_IDS`） | `sof-rpl.ri` + `sof-rpl-max98373-nau8825.tplg` | **應可用，尚未實機測試 (should work, untested)** |
| **CP714-2W-732F / CP714-2WN-71M6 / 77X9**（13 代 i7 零售，Zydron / KANO） | Core i7-1355U / i7-1365U（Raptor Lake-U，`06-ba`） | `a7a1`（平台候選 `a721`，KANO 對照未確認；`INTEL_RPLU_IDS`） | `sof-rpl.ri` + `sof-rpl-max98373-nau8825.tplg` | **應可用，尚未實機測試 (should work, untested)** |

### 各未測 SKU 首次開機建議檢查項目

1. **內顯驅動與螢幕點亮（所有非 `46a6` 的 12 代與 13 代型號，以及 `CP714-1WN-7988` 的 2560×1600 WQXGA 面板）**：確認 `xe` 驅動依 `xe.force_probe=` 綁定 `00:02.0` 內顯、eDP 內建螢幕正常顯示桌面且無破圖或黑畫面（`xe.enable_dpt=0`）、背光亮度可調；`CP714-1WN-7988` 另確認 2560×1600 解析度與 UI 縮放正常。
2. **13 代（CP714-2WN / Zydron）SOF 音效**：13 代的 PCH cAVS（PCI ID `8086:51ca` / `51cb`）在核心裡匹配 `rpl_desc`（`sound/soc/sof/intel/pci-tgl.c:252-283,295-296`）與 `rpl_nau8825_def`（`sound/soc/intel/common/soc-acpi-intel-rpl-match.c:461-467`、`sound/soc/sof/intel/hda.c:1661-1714`、`sound/soc/intel/boards/sof_nau8825.c:160-171,299-314`），開機時請求 `intel/sof/community/sof-rpl.ri` 與 `intel/sof-tplg/sof-rpl-max98373-nau8825.tplg`。`sof-rpl.ri` 在固定的 sof-bin v2025.12.2 裡是指向 `sof-tgl.ri` 的 symlink；profile 釘的是實體檔 `sof-bin-2025.12.2/sof/community/sof-tgl.ri`（SHA-256 `e3489dcb277e87eee8bc091ab7d51163a63c85541c22522775122b54263769f3`）。sof-bin 的 CalVer 不是 SOF 原始碼 tag：`thesofproject/sof` 沒有 `v2025.12` 或 `v2025.12.2`。該發布配方裡的 IPC3 拓樸元件是 `sof-tplg-v2.2.13`。在 SOF tag [v2.2.13](https://github.com/thesofproject/sof/blob/v2.2.13/tools/topology/topology1/platform/intel/rpl.m4) 的 `tools/topology/topology1/platform/intel/rpl.m4` 讀到的是註解 “no difference yet, use Alder Lake definitions” 加上 `include(\`platform/intel/adl.m4')`。核心 `rpl_nau8825_def` 與 `adl_nau8825_def` 的 SSP／HDMI／BT offload 旗標相同。sof-bin v2025.12.2 沒有 `sof-rpl-max98373-nau8825.tplg`，所以映像把 ADL 那份（SHA-256 `4beb29400d9beed0c80bcc11b3f4e82aad70a54d6e851638c81eb087a10d4de5`）裝成 RPL 檔名。ChromiumOS `sof-topology` ebuild 是把拓樸包裡的 `*.tplg` 裝進 `/lib/firmware/intel/sof-tplg`（`doins ./*.tplg`），那一步本身沒有比對 ADL 與 RPL 的位元組。equivalent per SOF/ChromiumOS sources, untested on 13th-gen hardware。首次在 CP714-2WN 開機時請檢查：雙顆 MAX98373 喇叭播放、內建 DMIC 收音、NAU8825 耳機孔音訊與插拔偵測。
3. **二供觸控板（`ELAN0000`）、觸控螢幕、Wi-Fi／藍牙與二供鏡頭（`Hi-556`）**：KANO 主機板的 LPSS I²C 與 AX211 CNVi 設計相同，但部分量產機採用二供觸控板 `ELAN0000`（I²C `0x15`，由 `vendor_dlkm` 的 `elan_i2c.ko` 驅動，alias `acpi*:ELAN0000:*`；驗證機的 `SYNA0000` `0x2c` 則走 `i2c_hid_acpi.ko`）。`CONFIG_I2C_HID_ACPI` 與 `CONFIG_MOUSE_ELAN_I2C` 在 lapis vmlinuz 都沒有編成內建，兩者都是 vendor_dlkm 模組。請確認觸控板游標、ELAN90FC 觸控螢幕與 Wi-Fi／藍牙連線；此外 `CP714-2WN` 部分批次搭載二供 MIPI 鏡頭 `Hi-556`（`INT3537:00`），開發者若開啟實驗性 `camera.libcamera` 需留意目前僅內建 `ov2740.yaml`。
4. **刷機前的 `kano-check.sh`（13 代 CP714-2WN）**：`install/kano-check.sh` 只對 12 代 Alder Lake-P 量產 stepping（`06-9a-03`／`06-9a-04`）印出 `RESULT: GO`；在 13 代 Raptor Lake（`06-ba`）上會回報 `RESULT: UNKNOWN`，請自行對照 MrChromebox 官方文件與支援表。

## ASUS Chromebook Vibe CX34 Flip（brya／mithrax）內建音效

CX34（Alder Lake，codec ACPI `RTL5682`，擴大機 `MX98360A`）不是 Spin 714。預設 KANO 映像多帶四份 SOF 拓樸，來源都是已釘選的 sof-bin v2025.12.2：`sof-adl-max98360a-rt5682.tplg`（`adl_rt5682_def` 在執行期組出的檔名）、`sof-adl-max98357a-rt5682.tplg`（擴大機若報成 `MX98357A`），以及 `sof-adl-max98360a-rt5682-2way.tplg` 與 `sof-adl-max98357a-rt5682-2way.tplg`。後兩份是 Linux v6.18 `sound/soc/sof/sof-pci-dev.c` `sof_tplg_table` 的 DMI 覆寫：`Google_Brya` 加上 `AUDIO_AMP-MAX98360_ALC5682VS_I2S_2WAY` 要 60a-2way，`AUDIO-AUDIO_MAX98357_ALC5682I_I2S_2WAY` 要 57a-2way。映像沒有 cmdline `tplg_filename`。這四份檔不會被 Spin 714 的 `10508825` + `MX98373` 點名。`-2way` 是 implemented, not verified on CX34 with the -2way file。

lapis 16658739 的音效 HAL（`libhalconfig_rust`）依 SKU 讀 `/vendor/etc/data/hal_configs/hal_config.xml`。這份 vendor 沒有該檔，而且這個建置的裝置探測是關閉的，所以 DRAS 用 `audio_default.xml`，不會依聲卡名稱打開 `audio_<card>.xml`。預設映像的 `audio_default.xml` 仍指向 Spin 714 的 `sof-nau8825`。要讓 Android 走 CX34 的卡，建置時設 `GBOS_CX34_AUDIO=1`（寫入 `sof-rt5682_mithrax`，PCM 為 `hw:sofrt5682` 的 0 喇叭、1 耳機／耳機麥、2–5 HDMI、99 內建麥）。內建麥的 `CaptureChannelMap` 是 `<FL>2</FL><FR>3</FR>`：DRAS 只讀子元素，CRAS 的文字清單（`-1 -1 0 1 …` 或 `2 3 -1 …`）會被當成空對照，格式轉換失敗後錄到靜音（Spin 714 的 0015 全零麥克風，v0.3.3 只改了 nau8825）。ChromeOS mithrax `HiFi.conf` 的 `CaptureChannelMap "2 3 -1 …"` 表示 FL 取 ALSA 通道 2、FR 取通道 3；`-2way` 拓樸的 DMIC PCM 99 仍是 4 通道。Spin 714 的 nau8825 對照仍是 `<FL>0</FL><FR>1</FR>`。這會換掉預設音效設定，不要用在 Spin 714。

`GBOS_CX34_AUDIO=1` 另外在 quiet 與 serial-debug 的核心命令列加上 `snd_sof_intel_hda_generic.dmic_num=4`。MrChromebox 韌體的 ACPI 沒有 NHLT 表，SOF 無法自行判斷 DMIC 數量。#15 的測試者回報：通道對照與 `-2way` 拓樸都在映像裡之後，內建麥要再加上這個參數才錄得到。Android 的 libmodprobe 在 insmod 時套用命令列上的 `module.param=value`（與現有的 `snd_sof_pci.ipc_type=0` 同一條路），不讀 modprobe.d。token 是 36 bytes 再加一個空白。預設 `GBOS_EC=typec` 的 serial-debug 是 1892 bytes，builder 上限是 1909（`COMMAND_LINE_SIZE` 2048，扣結尾 NUL、內建 `CONFIG_CMDLINE`、setup.c 的分隔空白，再留 64 bytes 給 kano-boot.sh）。直接加上去是 1929，所以 CX34 的 serial-debug 拿掉 `ignore_loglevel` 與 `loglevel=8`（earlycon、`keep_bootcon`、`printk.devkmsg=on` 留著），落到 1902 bytes。quiet 只在尾巴多這個 token，1800 變成 1837。`GBOS_EC=drain` 的 serial-debug 本來就滿 1909 且沒有那兩個 verbosity token，改拿掉共用的 `trace_instance=boot_mapped^traceoff@trace`，debug 1904、quiet 1839。旗標未設定或 `0` 時，命令列與預設 KANO 逐字相同，Spin 714 與其他 profile 也不變。維護者尚未在 CX34 實機確認，只有 #15 測試者回報過。

狀態：DRAS、內建麥對照與 `dmic_num=4` 是 implemented, not verified on CX34 hardware（`dmic_num=4` 僅 #15 測試者回報，維護者未實機確認）。`-2way` 拓樸是 implemented, not verified on CX34 with the -2way file。回報時請看 [排錯](TROUBLESHOOTING.md) 的檢查清單。

## 驗證機（`46a6` 工程樣機）實測紀錄

表中的實測紀錄除另有註明外來自開發者設定的映像（final26：serial-debug 預設、網路 adb、選單編輯器開啟），對象是那台 `46a6` 工程樣機；各列也明確標出推論與未測項目。`tests/builder/repro.sh` 當時證明那個 builder 與 final26 逐檔相同（只差刻意改過的 loader.conf，以及之後拿掉的 plain 選項 `lapis.conf`）。v0.2.1 的家族設定之後這句不再成立：開機命令列、兩個 RPL SOF 韌體檔，以及它們帶動的 vbmeta／super／initrd hash 鏈都和 final26 不同。較早映像的結果不是新版命令列的實機紀錄。

### serial-debug 還留著什麼

`lapis-debug.conf` 不帶 `console=ttyS0,115200n8`、`console=ttyS4,115200n8`、`console=uart8250,mmio32,0xfe03e000,115200n8`。這三個 token 在 KANO 上註冊不起 Linux tty：lapis 6.18.21 的 `CONFIG_SERIAL_8250_RUNTIME_UARTS=0`（`research/amd/lapis-kernel.config:3177`），debug 選項又拿掉 `8250.nr_uarts=4`，並用 pci-stub 佔住 LPSS UART `8086:51a8`。這不是「ttynull 先註冊、所以其他 console 類型都不會註冊」——Linux 允許不同類型的 console 同時輸出。在這張設定裡，正式 console 是內建的 `console=ttynull`；UART 上的 printk 來自 `earlycon=uart8250,mmio32,0xfe03e000,115200n8`，加上只在 debug 選項出現的 `keep_bootcon`（bootconsole 在 ttynull 註冊之後還留著）。`printk.devkmsg=on` 讓轉進 kmsg 的 logcat 從同一條 bootconsole 送出。earlycon 是單向輸出，不是可登入的 tty，也不是 getty。

QEMU 的功能測試會先拿掉映像上的 `console=`／`earlycon=`，再改成 COM1 的 `console=ttyS0` 與 I/O `earlycon`（`builder/image.py`）。原樣 ESP 開機鏈測試只在預設 quiet 時跑，quiet 本來就沒有序列埠。這兩項都不能代替 KANO MMIO UART 的實機紀錄。`tools/harness/kano-gbos-watch.py` 讀的是 AP UART 上的 printk（字面 `Kernel command line`），不開 `/dev/ttyS0`。

KANO 的 QEMU 沒有 GPU，所以完整 Android framework 開機與 system_server 不反覆重啟兩項是 `NOT_RUN`，
不是 PASS；原因會記在 `image.log`、`build-info.txt` 和建置摘要。其他 gate（包含新鮮且格式正確的裝置 probe、
沒有 `FATAL EXCEPTION IN SYSTEM PROCESS`、分割區完整 APK/APEX alignment）仍強制執行。
QEMU 通過不能取代 KANO 實機的 `sys.boot_completed=1`、framework 穩定性或桌面驗收。

三個 `console=` 加回套用 EC 變體之前的 debug 命令列是 1969 bytes。核心上限是 1973（`COMMAND_LINE_SIZE` 2048 − 1 − 73 bytes 的 `CONFIG_CMDLINE` − 1 byte 分隔空白），再扣 64 bytes 給 `kano-boot.sh` 之後 builder 只接到 1909。1969 放不進去，所以維持拿掉。套用變體之前 debug 是 1879 bytes、quiet 是 1787 bytes。KANO 預設映像套用 `typec` 之後，debug 是 1892 bytes（距核心上限 81 bytes，距 builder 限制 17 bytes），quiet 是 1800 bytes。兩者都含 systemd-boot 的 `initrd=\initrd.img ` 前綴。quiet 本來就沒有這三個 token。

**新使用者的預設映像也在實機上開過**（2026-10-12）：用全新 AVB 金鑰、quiet 預設、沒有 adb 的映像，模擬剛寫好的隨身碟
（所有分割區等於映像、/data 開頭清空、GPT 屬性為映像原始值），不按任何鍵開機：約 5 分鐘到 `BOOT_COMPLETED`，畫面停在
歡迎畫面（SetupWizard）；序列埠沒有任何輸出（quiet）；dmesg 顯示 `spi_intel`、`gsmi` 等被封鎖，沒有 kernel panic 或
system_server watchdog。首次開機在慢速隨身碟上有幾個 app（GMS、Play 商店）的 ANR，屬已知現象。這次開機 Android 只寫了
userdata、metadata、misc 三個分割區。

| 功能 | 狀態 | 證據 |
|---|---|---|
| 開機到 Googlebook 桌面 | 可用 | 內建 NVMe 開機 `boot_completed` 約 60 秒；OOBE、帳號登入、桌面都走完 |
| 螢幕 | 可用 | 需要 `xe.enable_dpt=0`（見 HOW-IT-WORKS） |
| 螢幕亮度 | 可用 | 攝影機固定曝光量測：亮度 0.05 → 0.9 時面板讀值 30 → 58 |
| 鍵盤 | 可用 | EC 模擬按鍵 → Android `getevent` 收到 `KEY_ESC`。2026-10-30 在 16658739 + `GBOS_EC=drain` 內建碟上：頂排亮度鍵不按 Fn 就能調亮度（加兩下 25 → 62、減三下 62 → 17） |
| 觸控板 | 可用 | Synaptics SYNA0000 06CB:CE92，Android 分類為 `TOUCHPAD`，實際操作游標移動 |
| 觸控螢幕、觸控筆 | 偵測到（未做點擊測試） | ELAN90FC 04F3:2FDB（含 Stylus），分類為 `TOUCH_MT`；需要有人實際觸碰螢幕才能驗證 |
| 喇叭 | 可用 | 兩顆 MAX98373；房間麥克風錄到 1 kHz 測試音（+70 dB）與鬧鐘音效預覽（+21～27 dB）；YouTube 有聲音 |
| 內建麥克風（DMIC） | 可用 | 喇叭 → DMIC 回授測試，1 kHz 從 -121 dB 升到 -42 dB |
| 耳機孔 | 未驗證 | NAU8825、jack 偵測已註冊，需要插入耳機測試 |
| Wi-Fi（AX211） | 可用 | 連上家用網路，ping 正常 |
| 藍牙（AX211） | 可開啟；睡醒後配對連線待驗證 | 3 秒開啟、0 次崩潰（在慢速 USB 隨身碟上，開機 I/O 高峰時藍牙堆疊會逾時崩潰，I/O 平穩後可開啟，見 JOURNAL）。2026-11-02 在 16658739 + drain 闔蓋喚醒後的同次開機盤點：State ON、crashed 0、已配對裝置 0、連線狀態 DISCONNECTED；這不代表已完成外設配對與重連測試 |
| 電源鍵 | 可用 | 亮螢幕時按下 → 關螢幕並 s2idle；休眠時按下 → 喚醒並亮螢幕。2026-10-30 在 16658739 + drain 內建碟上短按一次：PowerManager 記錄休眠原因 `power_button` |
| 上蓋開關 | 可用（v0.2） | 闔上 1 秒內休眠，打開喚醒（2026-10-30 在 16658739 + drain 內建碟上以 EC 模擬闔蓋 90 秒：休眠原因 `lid_switch`、開蓋喚醒原因 LID，沒有重開機）。v0.1 闔著時會在幾十秒內自己亮起；v0.2 映像闔著 300 秒、160 秒都沒亮（見下一列，2026-10-13 實測） |
| 休眠／喚醒（s2idle） | 可用（v0.2），鍵盤喚醒有已知問題 | 會進 s2idle。v0.1 待機留不住：每次暗中喚醒（RTC 鬧鐘、EC 事件）後，GKI 的 ACPI 電源鍵驅動都會送 `KEY_WAKEUP`，Android 當成喚醒鍵而亮螢幕，所以關螢幕或闔上蓋子後 7～76 秒就自己醒來（2026-10-13：關螢幕休眠 74 秒、闔蓋休眠 17.5 秒後醒，喚醒裝置都是 `Power Button`）。v0.2 起 KANO 映像帶 `gbos_wakefilter.ko`（`builder/kmod/build-gbos_wakefilter.sh`），電源鍵沒有喚醒系統時就丟掉這個 `KEY_WAKEUP`。2026-10-13 在隨身碟上的 v0.2 映像實測：闔蓋 300 秒期間暗中喚醒 10 次、160 秒期間 9 次，螢幕全程沒亮（觀察鏡頭畫面）；螢幕關閉時按電源鍵會亮。**已知問題**：螢幕關著時按內建鍵盤可能叫不醒螢幕：喚醒那一下按鍵在 i8042 resume 時被讀掉，模組判斷時還看不到任何按鍵事件，於是 `KEY_WAKEUP` 被丟掉（審查依核心原始碼推得，實機還沒測）；請用電源鍵或開合上蓋。這是已知問題，v0.2.1 沒有修。也沒有進到 S0ix：LPIT 的系統 residency 一直是 0，CPU package residency 則跟著休眠時間增加。2026-10-29／30 在 16658739 + `GBOS_EC=drain` 內建碟上：timeout 入睡後約 33 分鐘沒有自行亮屏，按鍵盤（左 Shift）能喚醒（PowerManager 喚醒原因 `WAKE_KEY`）；闔蓋 90 秒期間 EC 仍回報 S0、LPIT 系統 residency 仍為 0，S0ix 照舊沒有進入 |
| 平板模式開關 | 可用 | `SW_TABLET_MODE` 0/1 事件正確 |
| 電池電量 | 可用 | ACPI BAT0 |
| 「充電中」顯示 | 可用（v0.2） | v0.2 起 KANO 映像帶 ACPI 充電器驅動 `ac.ko`（`builder/kmod/build-ac.sh` 從固定版本的核心原始碼建置），只讀 ACPI `_PSR`，不送 EC 指令。QEMU 裡 `AC Adapter [AC] (on-line)`、healthd `chg=a`；KANO 實機（2026-10-13，隨身碟上的 v0.2 映像）接著充電器時 `BATTERY_CHANGED plugged=1`、狀態列顯示充電中。實際充電一直由 EC 自行處理，不受影響 |
| 鍵盤背光調整／睡眠關燈 | 依映像而異；候選部分可用，驗收未完成 | 2026-11-02 在 16658739 + `GBOS_EC=drain` 實測：Android 已找到鍵盤 LED，非互動狀態要求亮度 0；EC `kblight` 回報 0%、enabled -1，實際鍵盤 PWM 仍為 50%，鏡頭確認燈亮。模擬闔蓋與正常關機再開機後問題仍在。同日經受控工具將 PWM 50% → 0% → 50%，讀回與鏡頭均確認熄滅後恢復，GPIO 維持啟用；這證明目前 EC／硬體可調光，但不是 Android 路徑已修好。同日實測 Search＋頂排亮度鍵：Android 亮度 level 0 → 1 → 0、EC 舊亮度回報 0% → 3% → 0%，實際 PWM 始終 50%，鏡頭確認燈未變。快捷鍵可到達系統；持久修復與實體調光／睡醒恢復驗收尚未完成。未發布 R6 USB 候選已驗證控制端點與照片定性亮／滅，但 EC 回報級距為 0、3、5、8、10、12、15、17、19、22、100%，最後跳升是尚未解決的可用性缺陷。未發布 R8 候選含曲線來源修正，修正後曲線尚未實機測試；自動關燈、反覆睡醒、闔蓋、冷開機、S0ix 與待機耗電的完整驗收仍未完成。這些候選結果不能回推至已發布的 v0.3.0。 |
| 自動旋轉、光感測 | 不可用 | 感測器在 EC 的 sensor hub 後面，目前封鎖。2026-11-02 在 16658739 + drain 的 sensorservice 實際回報沒有感測器；這是 Android 的可用裝置盤點，不能據此認定機器沒有實體感測器 |
| 內建相機（IPU6 + OV2740） | 0023 選用 overlay 在 KANO 內建 SSD 與 USB 均通過實景驗收 | 預覽、JPEG、相簿重開、1080p 錄影和醒後再拍成功。連續實物橫移與模式切換穩定性仍待補驗。詳見 [v0.3.3 驗收](VERIFICATION-v0.3.3.md)。 |
| USB-A | 可用 | 隨身碟開機與讀寫 |
| USB-C 資料、外接螢幕 | 預設開啟，未由維護者實機確認 | KANO 建置未設定 `GBOS_EC` 時等於 `typec`（放行 `cros_ec`、`cros_ec_lpcs`、`cros_ec_dev`、`cros_ec_typec`、`cros_usbpd_notify`）。關掉用 `GBOS_EC=none` 或空的 `GBOS_EC`。`thunderbolt`、`cros_typec_switch`、`cros_ec_ucsi`、`cros_usbpd_charger` 仍封鎖。issue #12 的使用者回報 USB-C 畫面與底座可用；維護者尚未在實機確認。載入 EC transport 之後的硬體 S0ix 也尚未量到，休眠失敗的復原仍可能重設 AP |
| 指紋 | 不適用／封鎖 | GSPI 由 pci-stub 佔住 |
| TPM（Cr50） | 刻意封鎖 | 安全規則，見 SAFETY |

2026-11-02 的同次開機盤點中，闔蓋喚醒後登入畫面正常、網路 ADB 可讀，音訊播放／錄音 PCM 節點存在，媒體輸出指向喇叭且未靜音。音訊 dump 未見啟動後重啟事件；通知音靜音符合當下 SILENT 模式。這些是服務與端點的觀察，本輪沒有播放或收音，不能代替喇叭、麥克風與藍牙外設的睡醒後實測。

## 已知的系統現象

- `timberslide`、`gscd`、`udsattestation` 需要 EC／TPM，在這裡會被 vendor 端 `stop`（否則每次開機崩潰數十次、拖慢 init）。
- 休眠時 Wi-Fi 會斷線（2026-10-13 實測）：lapis 的 Wi-Fi 模組在進入休眠時主動斷線（`disconnect isUserTriggered=true`、
  `DEAUTH_LEAVING` reason 3），醒來後 5～7 秒重新連上。所以螢幕關閉後連不到網路 adb，要先喚醒（harness 用 EC 電源鍵）。
- `system_server` 的 watchdog 逾時設為 5 分鐘（給慢速儲存裝置的餘裕）。

## MKBP 與實驗性 `GBOS_EC=drain`（有限實機證據）

這一段是公開原始碼的研究結論，不是這台驗證機的新量測。上面休眠／喚醒那一列的 v0.2 實測（闔蓋不亮、電源鍵會亮、LPIT residency 為 0）維持原樣。wakefilter 的行為沒有改。

實體電源鍵和 console 的 powerbtn 走同一條 debounce 之後的路徑。只禁止 console powerbtn 擋不住真實按鍵。不是每一次被忽略的按下或放開都一定會進佇列。

上蓋、平板模式，以及 init 的 switch hook 也會把事件放進 MKBP。

`ALWAYS_REPORT` 只在 `host_set_events()` 接受該事件時，才是遮罩聯集的一部分；它不是無條件的 SCI 或 wake。MKBP 可以被設上，若落在 SCI 遮罩外面，仍然不會送 SCI。

重試不是一顆 78 秒的計時器。延後處理大約 1 秒，次數有限；第三次檢查之後那一輪停止，事件留著，新的事件可以再開始。中斷啟動失敗有一條不限次數的重試分支。`ap_comm_failure_count` 不能拿來證明從 10 月 17 日起每 78 秒重送一次電源鍵。

`GET_NEXT_EVENT` 會消費事件來源；佇列空了就清掉 MKBP active、取消延後處理、把失敗計數清掉。`_Q1B` 只做 `Notify(\_SB.CREC, 0x80)`，不消費 FIFO。

在查過的路徑裡，AP 重開或 S0ix 不會自動清掉 BUTTON 佇列。`mkbp_fifo_clear_keyboard()` 只清 `KEY_MATRIX`。`mkbp_clear_fifo()` 存在，但沒有看到 AP 生命週期呼叫它。sysjump 沒有被顯示成會清這個佇列，它也不是 EC 硬重設。EC 重設不是永久的。

哪一個事件會讓螢幕亮起來，目前不知道。`_Q03` 是 PWRB notify 路徑；`_Q1B` 不是。wakefilter 只在已 armed、沒有其他使用者輸入、而且選定的 PWRB wake count 沒有增加時，才丟掉 resume 的 `KEY_WAKEUP`；它放行 `KEY_POWER`。約 59 秒 ON 加 19 秒 OFF 和 Android timeout／autosuspend 相容，這是推論。不能說 MKBP 會自己偽造電源鍵；10-29 的 drain 實機觀察僅證明約 33 分鐘沒有自行亮屏，不能外推更長時間。

實驗性 `GBOS_EC=drain` 不是預設；10-29 的實機觀察涵蓋 transport 載入、約 33 分鐘沒有自行亮屏與鍵盤喚醒，完整休眠／喚醒驗收仍未完成。這個值只解除 `cros_ec` 和 `cros_ec_lpcs`，仍封鎖 `cros_ec_hwmon`、`cros_ec_rpmsg`、`cros_ec_uart`、`cros_ec_wdt`、`gpio_cros_ec`、`rtc_cros_ec`。實機結果與未驗證範圍見本頁開頭及 [驗收紀錄](VERIFICATION-v0.3.0.md)；啟用前仍須核對實際模組原始碼與相依、EC／AML 版本，先在可丟棄資料的 USB 測試，不要直接以內建碟當成先決驗證。先備份資料，休眠失敗恢復可能重設 AP。KANO 預設（`typec`）的 serial-debug 是 1892 bytes、quiet 是 1800 bytes。套用 EC 變體之前仍是 1879 與 1787。drain 的 serial-debug 拿掉 `ignore_loglevel` 和 `loglevel=8`（quiet 本來就沒有這兩個），讓加上六個 `EC_EXTRA_BLOCK` 名字之後仍是 1909 bytes，64 bytes 的餘裕還在；earlycon 留著。沒有把 `cros_ec_lpcs` 加進 early-boot modprobe：這份 checkout 沒有出貨的 vendor_dlkm `modules.dep`，consumer 不是這兩個模組的必要相依，既有的 GOOG0004 uevent 路徑會載入它們。QEMU 沒有 EC，停在 `EC ID not detected` 不能當成 drain 或 `HOST_SLEEP` 通過。
