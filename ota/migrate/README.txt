Tab5 パーティション拡張 移行キット (2026-12-27)
==================================================
ota_0 / ota_1 を各 6.0MB -> 7.44MB (0x770000) に拡張。
TFLite-micro(microWakeWord) 追加のための空き確保。
※これはOTAではできない変更なので、1回だけUSBで焼きます。

含まれるファイル
- bootloader.bin          -> 0x2000
- partition-table.bin     -> 0x8000   (新レイアウト)
- ota_data_initial.bin    -> 0xf000   (起動スロットを ota_0 にリセット)
- bluetti-tab5.bin        -> 0x20000  (アプリ)

焼き方 (esptool)
  python -m esptool --chip esp32p4 -b 460800 \
    --before default_reset --after hard_reset \
    write_flash --flash_mode dio --flash_size 16MB --flash_freq 80m \
    0x2000 bootloader.bin \
    0x8000 partition-table.bin \
    0xf000 ota_data_initial.bin \
    0x20000 bluetti-tab5.bin

重要（データを守る）
- 絶対に erase_flash を先に実行しない（NVS=登録号機・統計・容量が消えます）。
- 上のコマンドは 0x9000 の nvs を書かないので、登録号機/統計はそのまま残ります。
- 焼いた後、アイリス(ウェイクモデル)の格納先が 0xF00000 に移動したため、
  モデルだけ1回だけ再取得が必要です（設定から再ダウンロード）。
- 1台につき1回でOK。以降は普通にOTAで更新できます。

注意（配信）
- このビルドは OTA ベータchには流さないこと。旧レイアウト(6.0MB)の機体に
  流すと噛み合いません。全機がこの移行を終えてから、以降のOTAビルドは
  新レイアウト前提で配信します。
