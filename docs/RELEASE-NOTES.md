# Googlebook Anywhere v0.3.2

<!-- release-status: unreleased -->

這一段收集 v0.3.1 之後已進入 main 的變更，內容還沒整理完：ROG Ally 診斷 profile、共用維護媒體與相機候選等其他變更，以及各項的實機範圍，要在發版前補齊並核對。v0.3.1 與更早的內容見 [完整版本紀錄](RELEASE-HISTORY.md)。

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
- v0.3.1 之後：0013 測試可辨識相機，但預覽仍是黑畫面；後續開發中的 0014 測試 USB 已到桌面並核對執行期身分；實機相機串流驗證已通過，但 CPU 影像處理器拒絕兩條輸出串流，預覽仍黑、拍照未通過，睡醒恢復仍待實測；詳見 [KANO 狀態](STATUS-KANO.md)。
