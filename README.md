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
3. ✅ ダッシュボードv1
4. ✅ タッチ操作（号機切替・パネル切替・AC/DC/LED・長押しで4画面一覧）
5. ✅ C6(esp-hosted/SDIO/VHCI) 経由の BLE スキャン — AORA300 を検出
6. ✅ BLE接続 → FF00/FF01/FF02 探索 → MTU256 → `bluetti_crypto` ハンドシェイク →
   暗号化Modbusで号機1の実データ(SOC/電力/温度/AC・DC・LED状態)をダッシュボードへ
7. ⬜ 日本語フォント(CJK)
8. ⬜ 統計画面 / 照明(G53 MOSFET) / 設定（サイドバー）/ 複数号機の実接続

## BLEハンドシェイクの要点（ハマりどころ）

- 購読は **FF01 の最初のCCCD** に書く（FF02側のCCCDを拾わない）
- 接続直後に **MTUを256へ拡張**（ハンドシェイク第2段で約146バイト書込が必要）
- レジスタ: 読 100(SOC等)/140(AC・DC入出力)/2007(LED/AC/DC状態)/6005(温度)、
  書 2011=AC 2012=DC 2007=LED

## 無線スタック（確定）

- ESP32-P4 は無線なし → **ESP32-C6** が esp-hosted(SDIO, VHCI) で BLE を担当
- 依存: `espressif/esp_hosted ^2.4`, `espressif/esp_wifi_remote ^1.0`
- 必須 sdkconfig: `ESP_WIFI_REMOTE_ENABLED`, `SLAVE_IDF_TARGET_ESP32C6`,
  `ESP_HOSTED_SDIO_HOST_INTERFACE`, `ESP_HOSTED_MEMPOOL_PREFER_SPIRAM`,
  `ESP_HOSTED_DFLT_TASK_FROM_SPIRAM`, `BT_CONTROLLER_DISABLED`,
  `BT_NIMBLE_ENABLED`, `BT_NIMBLE_TRANSPORT_UART=n`, 主タスクスタック 16KB
- menuconfig で手動: ESP-Hosted → **Enable Hosted Nimble Bluetooth support (VHCI)**
- SDIO GPIO(Tab5): CLK=12 CMD=13 D0=11 D1=10 D2=9 D3=8 Reset=15（4bit, 20MHz）
- BLUETTI BLE: Service FF00 / Notify FF01 / Write FF02

## 注意

- 既存のCoreS3版 (`bluetti-cores3`) には一切変更なし。独立プロジェクト。
- デコンパイルしたBLUETTIアプリのソースは**コミットしない**（レジスタ番号・意味のみ参照）。
- Bluetoothパスワードを平文で保存・表示しない方針は本移植でも維持。
