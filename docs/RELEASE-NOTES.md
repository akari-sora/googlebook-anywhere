# Googlebook Anywhere v0.3.2

<!-- release-status: released -->

v0.3.2 讓 KANO 預設開啟 USB-C（typec），補上 CX34 內建音效所需的 SOF 拓樸與選用 DRAS 設定，加入相機 0016 metadata 診斷，並納入 ROG Ally 診斷 profile 與共用維護媒體的後續開發。各項實機範圍不同；CX34 音效與 0016 相機尚未在對應硬體完成驗收。v0.3.1 與更早的內容見 [完整版本紀錄](RELEASE-HISTORY.md)。

## KANO 預設開啟 USB-C（typec）

- KANO 建置沒有設定 `GBOS_EC` 時等於 `GBOS_EC=typec`：放行 `cros_ec`、`cros_ec_lpcs`、`cros_ec_dev`、`cros_ec_typec`、`cros_usbpd_notify`，讓 USB-C 做 USB3 與 DisplayPort alt mode。`sensors`、`buttons`、`drain` 仍須明確選用，而且 `drain` 不能和其他功能並用。其他機型維持不放行；對它們設 `typec` 仍會拒絕。
- 關掉：`GBOS_EC=none`，或把 `GBOS_EC` 設成空字串。`thunderbolt`、`cros_typec_switch`、`cros_ec_ucsi`、`cros_usbpd_charger` 維持封鎖。
- 載入 EC transport 之後，休眠失敗的復原仍可能重設 AP 並丟失進行中的寫入。硬體 S0ix 尚未量到。這是維護者接受的安全模型變更，不是新的實機驗收。
- USB-C 外接畫面與底座能用，是 issue #12 的使用者回報（零售 CP714-2W、v0.3.0、stock 韌體加 MrChromebox RW_LEGACY）。維護者尚未在實機確認。已發布的 v0.3.0 與 v0.3.1 映像仍是當時的預設（EC 封鎖）。
- 套用 typec 之後，serial-debug 命令列是 1892 bytes、quiet 是 1800 bytes，都在 builder 的 1909 bytes 限制內。drain 的 serial-debug 仍是 1909 bytes。

## CX34（brya／mithrax）內建音效

- 預設 KANO 映像多帶 sof-bin v2025.12.2 的 `sof-adl-max98360a-rt5682.tplg` 與 `sof-adl-max98357a-rt5682.tplg`。ADL 的 `RTL5682` + `MX98360A` 在註冊聲卡前會要第一份；擴大機若是 `MX98357A` 則要第二份。Spin 714 仍只點名原來的 max98373 + nau8825 拓樸。
- 同一發布再加兩份普通 `[[firmware]]` runtime 釘選：`sof-adl-max98360a-rt5682-2way.tplg` 與 `sof-adl-max98357a-rt5682-2way.tplg`。Linux v6.18 `sound/soc/sof/sof-pci-dev.c` 的 `sof_tplg_table` 在 `DMI_PRODUCT_FAMILY=Google_Brya` 且 OEM 字串是 `AUDIO_AMP-MAX98360_ALC5682VS_I2S_2WAY` 時改要 60a-2way；`AUDIO-AUDIO_MAX98357_ALC5682I_I2S_2WAY` 則要 57a-2way。沒有 cmdline `tplg_filename`。原來的非 2way 兩份仍在。
- DRAS 不會依聲卡名稱選 `hal_configs/audio_<key>.xml`。預設 `audio_default.xml` 仍是 `sof-nau8825`。`GBOS_CX34_AUDIO=1` 才改成 `sof-rt5682`（`hw:sofrt5682` 的喇叭、耳機、耳機麥、內建麥、HDMI）。這個選項會換掉 Spin 714 的音效設定。CX34 內建麥的 `CaptureChannelMap` 是 `-1 -1 0 1 -1 -1 -1 -1 -1 -1 -1`（DRAS 把清單讀成 index=ALSA channel、value=output channel）。Spin 714 的 nau8825 對照不變。
- 有 `--adb-pubkey` 時，`kano-adb.sh` 在 `settings put` 重試一次後仍回 124，會改跑 `settings get`。get 印出 `1` 才當作這個設定已寫入，包含 get 自己回 124 但印出 `1`。確認是 `1` 才設定 `service.adb.listen_addrs=tcp:5555`。值不是 `1`，或 get 沒有可用的輸出，就照舊以非 0 結束，不開網路 adb。沒有 `--adb-pubkey` 的預設建置不包含這支腳本。
- 狀態：`-2way` 拓樸是 implemented, not verified on CX34 with the -2way file。內建麥對照與 `GBOS_CX34_AUDIO=1` 的 DRAS 是 implemented, not verified on CX34 hardware。檢查清單見 [排錯](TROUBLESHOOTING.md)。

## 相機

- KANO 的 `camera.libcamera` 仍是預設關閉的實驗選項。
- 0015 測試已到桌面並核對 USB 開機身分；列出一台相機但預覽黑屏，快門嘗試後未查到新圖片，同次 crash buffer 顯示 metadata 驗證中止。睡醒後 boot ID 與 slot 不變，相機仍黑屏。
- 0016 新增 metadata 診斷修補。HAL 已編譯，Android 17 catalog 的 348 個標準 tag 與出貨目標相符；簽署映像與保留資料版已完成離線驗證。實際出錯的 tag 尚未確認，映像尚未寫入實體碟，也尚未在 KANO 上做實機拍攝驗收。詳見 [KANO 狀態](STATUS-KANO.md)。

## 說明文件

- 排錯文件補上 v0.2.3 的 adb 首次設定繞過法（issue #6）。這是回報者在 CX34 上驗證，不是維護者實機複驗。
- 文件把 issue #3、#6、#8、#13 的機型寫成 ASUS Chromebook Vibe CX34 Flip（CX3401，1920x1200）。#3 的機型仍只是較可能，不是已確認。
- 相容表收錄零售 CP714-2W-5682 的使用者回報（HDMI 可用；v0.3.0 上 USB-C 外接畫面需 `GBOS_EC=typec`）。維護者尚未在該機確認。

## ROG Ally 診斷 profile

- 新增 ROG Ally RC71L 的 `probe-only` 診斷 profile（GOP + SwiftShader）。候選映像通過 QEMU／映像檢查與獨立讀回；實機開機、手把、Wi-Fi 與記憶卡皆未驗收。近期候選在 vendor AVB 封裝失敗，沒有已驗收的實機映像。詳見 [新機型](NEW-DEVICE.md)。

## 共用維護媒體

- 共用診斷映像與唯讀選單有後續開發，控制器可綁定可選的 `rog-ally` 來源。診斷選單仍只做唯讀預覽，沒有呼叫寫入控制器。安裝、更新與復原仍未接入維護啟動流程；KANO、HX370、ROG Ally 也尚未用同一支 USB 完成實機驗證。詳見 [共用安裝器](UNIVERSAL-INSTALLER.md)。

## 發行與驗證範圍

- 發行產物是安裝／建置腳本封存包與 SHA-256；不提供 Google 系統映像、韌體或簽章私鑰。
- 實驗室候選映像的離線或 QEMU 檢查不是完整 Android 開機或硬體驗收。
