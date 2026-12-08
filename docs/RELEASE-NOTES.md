# Googlebook Anywhere v0.3.5

<!-- release-status: released -->

## 中文

這一版處理 ASUS CX34（brya／mithrax）內建麥克風，並更新 KANO 內建 SSD 的實測紀錄。

CX34 內建麥克風：`GBOS_CX34_AUDIO=1` 的建置現在有兩項設定。DRAS 的 `CaptureChannelMap` 改寫成 DRAS 讀得懂的 `<FL>2</FL><FR>3</FR>` 元素（Spin 714 維持 `<FL>0</FL><FR>1</FR>`）。核心命令列另外加上 `snd_sof_intel_hda_generic.dmic_num=4`，因為 MrChromebox 韌體的 ACPI 沒有 NHLT 表，SOF 無法自行得知 DMIC 數量。這項參數來自 [issue #15](https://gitlab.com/aa22396584/googlebook-anywhere/-/issues/15) 測試者的回報。旗標未設定或為 `0` 時，所有機型的開機命令列與先前逐字相同，Spin 714 不受影響。

為了讓 serial-debug 項目留在 1909 bytes 的命令列上限內，`GBOS_CX34_AUDIO=1` 時預設的 serial-debug 項目會拿掉 `loglevel=8` 與 `ignore_loglevel`（`GBOS_EC=drain` 則拿掉 `trace_instance=boot_mapped^traceoff@trace`）。

測試狀態：這兩項變更只在 CI 與隔離環境測試過，包含逐字比對預設命令列與各種 `GBOS_EC` 組合的長度。維護者沒有在 CX34 實機驗證。目前只有 issue #15 的測試者回報，用這組設定內建麥克風可以錄音。

KANO 文件：新增 2026-12-02 至 12-03 的內建 SSD 實測紀錄，包含保留資料更新、內建 A 槽開機、相機與麥克風錄製，以及 Android 休眠後再拍。色彩調整、連續物體橫移與模式切換的重複測試仍未完成。

## English

This release covers the built-in microphone on the ASUS CX34 (brya, mithrax) and updates the KANO internal-SSD record.

CX34 built-in microphone: a build with `GBOS_CX34_AUDIO=1` now carries two settings. The DRAS `CaptureChannelMap` is written as the `<FL>2</FL><FR>3</FR>` elements that DRAS can read (the Spin 714 keeps `<FL>0</FL><FR>1</FR>`). The kernel command line also gains `snd_sof_intel_hda_generic.dmic_num=4`, because the MrChromebox firmware ACPI has no NHLT table and SOF cannot see how many digital microphones are fitted. That parameter comes from the tester's report in [issue #15](https://gitlab.com/aa22396584/googlebook-anywhere/-/issues/15). With the flag unset or `0`, the boot command line of every profile is byte-identical to the previous release, so the Spin 714 is unaffected.

To keep the serial-debug entry within the 1909-byte command-line limit, the default serial-debug entry drops `loglevel=8` and `ignore_loglevel` when `GBOS_CX34_AUDIO=1` is set (`GBOS_EC=drain` drops `trace_instance=boot_mapped^traceoff@trace` instead).

Test status: both changes were tested in CI and in isolated tests, including byte-for-byte comparison of the default command lines and their lengths across the `GBOS_EC` combinations. The maintainers have not verified them on CX34 hardware. So far only the issue #15 tester has reported that the built-in microphone records with this configuration.

KANO documentation: adds the 2026-12-02 to 12-03 internal-SSD record, covering the keep-data update, boot from internal slot A, camera and microphone recording, and a photo after Android sleep. Color tuning, continuous object motion and repeated mode-switch tests remain open.
