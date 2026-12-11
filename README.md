# BLUETTI コントローラー — M5Stack Tab5 (ESP32-P4) 移植

CoreS3版 (`bluetti-cores3`) の M5Stack Tab5 への移植プロジェクト。
ESP-IDF v5.4 + LVGL v9、画面は **横向き 1280×720**。

現状: ツールチェーン・暗号処理・Modbusロジックが Tab5(ESP32-P4) 上で
**実機動作確認済み**。横向きLVGLダッシュボード(v1, 英語ラベル・仮データ)を実装中。

## 構成

| ファイル | 内容 | 状態 |
|---|---|---|
| `main/bluetti_crypto.*` | V2 BLE暗号ハンドシェイク | 実機検証済み。ESP-IDF 5.4のmbedTLS 3.x向けに関数名のみ調整 (`mbedtls_md5_ret`→`mbedtls_md5` 等) とログ差し替え |
| `main/bluetti_modbus.*` | CRC・要求組み立て・応答解析・レジスタ読み出し | 実機検証済み（挙動はCoreS3版と同一） |
| `main/main.cpp` | 自己テスト → 横向きLVGLダッシュボード描画 | 実装中 (v1) |
| `main/idf_component.yml` | `espp/m5stack-tab5` BSP (v1.5.1) 依存 | — |
| `sdkconfig.defaults` | esp32p4 / USB-JTAGコンソール / 16MB flash / PSRAM / LVGL設定 | — |
| `partitions.csv` | factory 6MB ほか | — |

## ビルド手順

ESP-IDF の PowerShell / ターミナルで:

```
cd bluetti-tab5
idf.py set-target esp32p4
idf.py build
idf.py -p COMxx flash monitor
```

※ LVGLの大きいフォント (Montserrat 28 / 48) を使うため、`idf.py menuconfig` または
SDK Configuration Editor で有効化すること（`sdkconfig.defaults` にも記載済み）。

monitorに自己テストが出てから、画面に横向きダッシュボードが表示されれば成功:

```
=== BLUETTI Tab5 ===
read req reg100 x6: 01 03 00 64 00 06 84 17
parsed: SOC=85  packV=5000(0.01V)  packI=-20(0.1A)  state=2  minEmpty=300
crypto init ok (ready=0, buffered=0)
dashboard built
```

## ハードウェア

- ESP32-P4 (デュアルRISC-V)、ネイティブ縦パネル 720×1280 → LVGLで90°回転し横向き利用
- 16MB flash / 32MB PSRAM、無線は別チップ ESP32-C6
- Grove Port.A: GND / Ext5V / **G53(SIG/黄)** / G54 ← 外部照明(MOSFET)用
- USB-C = USB-Serial-JTAG（コンソール兼書き込み）

## ロードマップ

1. ✅ 土台（暗号・Modbus）を実機確認
2. ✅ 横向きLVGL画面
3. ⬜ ダッシュボードv1の仕上げ（レイアウト微調整）
4. ⬜ 日本語フォント(CJK)
5. ⬜ タッチ操作（号機切替・パネル切替・長押しで4画面一覧）
6. ⬜ Wi-Fi (C6 / esp-hosted) → BLE (esp-nimble-cpp) で接続・ハンドシェイク・実データ
7. ⬜ 統計画面 / 照明(G53 MOSFET) / 設定（サイドバー）

## 注意

- 既存のCoreS3版 (`bluetti-cores3`) には一切変更なし。独立プロジェクト。
- デコンパイルしたBLUETTIアプリのソースは**コミットしない**（レジスタ番号・意味のみ参照）。
- Bluetoothパスワードを平文で保存・表示しない方針は本移植でも維持。
