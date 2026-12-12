# BLUETTI コントローラー（M5Stack Tab5 版）

BLUETTI のポータブル電源に Bluetooth で直接つなぎ、残量・入出力・電力量を表示して、
AC / DC 出力をタッチや Siri で切り替える M5Stack Tab5（ESP32-P4）用のプログラムです。
最大4号機まで登録して同時に接続でき、Wi-Fi につなぐと iPhone の Siri やブラウザからも操作できます（Wi-Fi は初期状態でオフ）。
microSD カードを挿すと設定を自動でバックアップし、書き込みソフトで新しい版にしても設定が自動で戻ります。1分ごとの記録（CSV）も残します。

CoreS3 版（[`bluetti-cores3`](https://github.com/xcygnus764/bluetti-cores3)）の Tab5 移植版です。画面は横向き 1280×720、電力量の計算方式は CoreS3 版と同じです。

## どのガイドを読めばいい？

| あなた | 読むもの | 書き込み方法 |
|---|---|---|
| とにかく使いたい（プログラムの知識なし） | **`BLUETTI-Tab5-easy-guide.pdf`**（かんたんガイド） | `firmware/bluetti-tab5-firmware.zip` を展開して EasyLoader で Burn |
| プログラムを変更したい・開発環境がある | **`BLUETTI-Tab5-advanced-guide.pdf`**（上級者向けガイド） | ESP-IDF v5.4.5 でビルドして書き込み |
| 不具合や未対応機種の調査に協力する | **`BLUETTI-Tab5-log-guide.pdf`**（ログの取り方ガイド） | — |

ファイル名をクリックし、右上のダウンロードボタン（↓）でダウンロードできます。

> `firmware/bluetti-tab5-firmware.zip` で書き込むと、Tab5 に保存された登録号機や設定は初期化されます。SD カードがあれば起動時に自動で復元されます。

## 動作確認済み

- 本体：M5Stack Tab5（ESP32-P4、電池内蔵、横向き 1280×720）
- ポータブル電源：BLUETTI AORA300（Elite 300）、AORA10
- PC：Windows 11
- 無線：ESP32-C6（esp-hosted / SDIO）経由の BLE 接続と Wi-Fi STA
- Wi-Fi / Siri：iPhone のテザリング経由で、ショートカット（Siri）からの AC / DC 操作と状態の読み上げ、`bluetti.local` の操作ページ・`/stats`・`/settings`・`/sd`、Siri ショートカット追加用 QR コード（画面と Web）
- EasyLoader（`firmware/bluetti-tab5-firmware.zip`）での書き込み、ビルドごとのマージ bin 自動生成
- microSD カード：設定の自動バックアップと、書き込み後の自動復元（欠けたキーのみ補完）、設定画面の BACKUP NOW / RESTORE、1分ごとの CSV 記録、`/stats` の統計グラフ（日・月・年）
- 画面上部のスライドで明るさ調整、Tab5 本体の電池残量・充電状態の表示、ビープ音と音量調整
- 調査用の記録：レジスタ調査（REG DUMP → `REGDUMPn.TXT`）、操作の履歴（`EVENTS.TXT`）、再起動の時刻と理由（`BOOT.TXT`）。`bluetti.local/sd` から取り出し
- 残り時間（LEFT / FULL、本体計算値＋自前推定）、電池の電圧と W（CELL）、電池温度、機種からの定格容量の自動設定（AUTO）
- 外部照明（Grove - MOSFET を Port.A に接続、G53 で PWM 調光）：`bluetti.local` と Siri「明るさ0〜10」

同じ世代（暗号化 V2 プロトコル）の他の機種でも動く可能性がありますが、未確認です。

## ファイル構成

| パス | 内容 |
|---|---|
| `firmware/bluetti-tab5-firmware.zip` | 書き込みソフト（M5Stack EasyLoader Packer で作成、Windows 用） |
| `BLUETTI-Tab5-easy-guide.pdf` | かんたんガイド（書き込みと使い方） |
| `BLUETTI-Tab5-advanced-guide.pdf` | 上級者向けガイド（開発環境・ビルド・配布ファイルの作り方を含む） |
| `BLUETTI-Tab5-log-guide.pdf` | ログの取り方ガイド（レジスタ調査・操作履歴・再起動履歴の取り出し方） |
| `main/main.cpp` | 本体プログラム（画面・タッチ・電力量・統計・設定・SD・音） |
| `main/bluetti_crypto.*` | BLUETTI の V2 暗号ハンドシェイク |
| `main/bluetti_ble.*` | BLE 接続・Modbus レジスタ読み書き |
| `main/bluetti_web.*` | Wi-Fi 時の HTTP サーバー・Siri API・QR |
| `main/bluetti_sound.*` / `bluetti_backup.*` / `bluetti_wifi.*` | 音／SD バックアップ・復元／Wi-Fi・NTP |
| `scripts/merge_bin.py` | 書き込み用の1ファイル（`bluetti-tab5-merged.bin`）を作る |
| `CMakeLists.txt` / `sdkconfig.defaults` / `partitions.csv` | ビルド設定 |

## ビルド（概要）

ESP-IDF v5.4.5 のターミナルで:

```
idf.py set-target esp32p4
idf.py build
idf.py -p COMxx flash monitor
```

ビルドのたびに EasyLoader 用の `build/bluetti-tab5-merged.bin` が自動生成されます。詳しくは上級者向けガイドを参照してください。

## 注意

- 非公式ツールです。BLUETTI 社・M5Stack 社とは関係ありません。使用は自己責任でお願いします。
- 電力量・残量の値は、数秒ごとの読み取りから計算した目安です。
- デコンパイルした BLUETTI アプリのソースはコミットしていません（レジスタ番号・意味のみ参照）。
- 本体画面のラベルは英語です（LVGL の CJK フォント未搭載のため）。Web ページは日本語です。

<a name="donate"></a>

## 寄付・サポート

このプロジェクトが役に立った方からの寄付を受け付けています（任意です）。日本国内の方は PayPay で送れます。

- PayPay アプリで「送る」→ 送金先の検索で PayPay ID **`xcygnus7641`** を入力して送金してください。

使っていただくだけでも大歓迎です。開発の継続の励みになります。

## クレジット

- 通信と暗号化の処理は [nicpottier/bluetti-esp32-controller](https://github.com/nicpottier/bluetti-esp32-controller)（MIT License）を移植した CoreS3 版からの移植です。
- 画面・タッチ・音・SD・RTC・電池は espp の M5Stack Tab5 BSP、BLE は NimBLE、Wi-Fi / BLE トランスポートは esp-hosted / esp_wifi_remote を使っています。
- 書き込みソフトは M5Stack の EasyLoader Packer（esptool 内蔵）で作成しています。
- 画面フォント：Montserrat（SIL Open Font License）。ガイド PDF のフォント：IPAexゴシック（IPA フォントライセンス）。
