# OTA（無線アップデート）の仕組みと、更新の出し方

Tab5 は 2 面の OTA パーティションを持ち、本体の **SETTINGS → FIRMWARE UPDATE** から
GitHub を見て更新します。チャンネルはファームに埋め込み（`bluetti_ota.cpp` の
`FW_CHANNEL`）: `release`（一般）と `beta`（検証）。

## フォルダ構成

```
flash.html             通常版の書き込みページ（公開）
flash-beta.html        検証版の書き込みページ（合言葉はテスターに個別に伝える）
manifest-release.json  通常版の書き込み定義
manifest-beta.json     検証版の書き込み定義
ota/
  release/
    latest.txt              最新バージョン名（例: 2026-12-15.1）
    bluetti-tab5.bin         アプリ本体（OTA はこれを取得）
    bootloader.bin           初回書き込み用
    partition-table.bin      初回書き込み用
    ota_data_initial.bin     初回書き込み用
  beta/                      release と同じ 5 ファイル
```

初回だけ 4 ファイルを個別の番地に書き込みます（bootloader @0x2000 /
partition-table @0x8000 / ota_data_initial @0xf000 / app @0x20000）。
設定領域（nvs @0x9000）は書かないので、登録済みの号機・容量は残ります。

## GitHub Pages を有効にする（1回だけ）

Settings → Pages → Build and deployment → **Deploy from a branch** →
Branch: `main` / フォルダ: `/ (root)` → Save。
数分後、`https://xcygnus764.github.io/Bluetti-Tab5/flash.html` が開けます。

## 更新を出す手順

1. `bluetti_ota.cpp` の `FW_VERSION` を新しい版に（日付.通し番号。例: 同じ日の2本目なら 2026-12-15.2、翌日なら 2026-12-16.1）、`FW_CHANNEL` を
   `beta`（検証）か `release`（本番）に設定してビルド。
2. `build/` から次をコピーして、該当チャンネルのフォルダに置く:
   - `bluetti-tab5.bin`（アプリ本体 … OTA 用）
   - `bootloader.bin`, `partition_table/partition-table.bin`,
     `ota_data_initial.bin`（初回書き込み用）
3. そのチャンネルの `latest.txt` を、`FW_VERSION` と同じ文字列に更新。
4. commit & push。

これで、そのチャンネルの端末が FIRMWARE UPDATE を押すと更新が出ます。
検証で問題なければ、同じ手順を `release` 側にも行えば一般公開されます。
