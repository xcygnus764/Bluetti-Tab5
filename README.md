# Display Plus — BLUETTI コントローラー（M5Stack Tab5 版）

<a name="donate"></a>

## 寄付・サポート

このプロジェクトが役に立った方からの寄付を受け付けています（任意です）。日本国内の方は PayPay で送れます。

- PayPay アプリで「送る」→ 送金先の検索で PayPay ID **`xcygnus7641`** を入力して送金してください。

使っていただくだけでも大歓迎です。開発の継続の励みになります。

#### 寄付のお礼

| | 対象 | できること |
|---|---|---|
| 寄付者コード | 寄付してくださった方（金額は問いません） | 起動時の寄付画面をオフにする |
| Homeコード | **寄付の合計が3,000円以上の方**（2027年1月1日から） | **Display Plus Home**（iPad やタブレットで見る大画面）を使う |

どちらも一度入力すれば、ずっと使えます。残量の確認、AC / DC の操作、Siri、自動ルールなど、そのほかの機能は寄付がなくても使えます。

### サポートチャット（LINE オープンチャット）

質問・不具合報告・情報交換は、LINE オープンチャット「**のんちゃんの Display Plus**」へどうぞ。

- 参加リンク: **[のんちゃんの Display Plus に参加する](https://line.me/ti/g2/EJobyvhnVlSOtJZX2fo8GJFk9t2NbvoTp83M6g?utm_source=invitation&utm_medium=link_copy&utm_campaign=default)**
- または下の QR を LINE の QR リーダーで読み取ってください（画像をクリックでも開けます）。

<a href="https://line.me/ti/g2/EJobyvhnVlSOtJZX2fo8GJFk9t2NbvoTp83M6g?utm_source=invitation&utm_medium=link_copy&utm_campaign=default"><img src="docs/line_openchat_qr.png" width="240" alt="LINE オープンチャット のんちゃんの Display Plus に参加する"></a>

## Display Plus とは

**Display Plus** は、BLUETTI のポータブル電源に Bluetooth で直接つなぎ、残量・入出力・電力量を表示して、
AC / DC 出力をタッチや Siri で切り替える M5Stack Tab5（ESP32-P4）用のソフトウェアです。
純正の無線ファームのままなら3台、8台版の無線ファームで8台、CoreS3 子機を足すと最大13台まで同時に接続でき、Wi-Fi につなぐと iPhone の Siri やブラウザからも操作できます（Wi-Fi は初期状態でオフ）。
一度書き込めば、以降は Wi-Fi 経由の OTA（SETTINGS → FIRMWARE → CHECK → UPDATE NOW）や SD カードだけで本体更新できます。初回書き込みも、PC の Chrome / Edge からブラウザだけで行えます（`flash-tool.html`、esptool-js）。
microSD カード（必須）に設定を自動でバックアップし、新しい版にしても設定が自動で戻ります。1分ごとの記録（CSV）も残します。カードが入っていないと、挿すまで案内が出ます。
Tapo のプラグや電球も Tab5 から直接操作でき、消費電力（W）や今日の電力量（kWh）を自動ルールの条件にできます。

### ログの自動送信について

不具合の調査と改善、新しい機種への対応のために、週に1回と、異常な再起動のあとに、ログを開発者（のんちゃん）の Discord へ自動で送ります。はじめて使うときは、同意とニックネームの入力が必要です。以前から使っている方は、参加しなくても今までどおり使えます。

- **送るもの**：ニックネーム、ソフトの版、BLUETTI の機種・電力・本体内の値、操作・再起動・通信の履歴（日時つき）、近くの BLUETTI などの名前と電波の強さ、車の記録（つないだときだけ）
- **送らないもの**：Wi-Fi の名前とパスワード、天気用の場所、録音した声。製造番号と Bluetooth のアドレスは、一部を伏せて送ります

CoreS3 版（[`bluetti-cores3`](https://github.com/xcygnus764/bluetti-cores3)、今の名前は **Display Nano**）の Tab5 移植版です。CoreS3 1台だけで使いたい方は [Display Nano のページ](https://xcygnus764.github.io/Bluetti-Tab5/nano.html) へ。画面は横向き 1280×720、電力量の計算方式は CoreS3 版と同じです。

## Tab5 の入手先

Display Plus は **M5Stack Tab5**（型番 **M5STACK-C145**）で動きます。

| お店 | 備考 |
|---|---|
| [スイッチサイエンス](https://www.switch-science.com/products/10378)（国内正規販売店） | 税込 11,044 円（2026-12-20 時点）。平日 14 時までの支払いで当日発送 |
| 千石電商 秋葉原本店など | 店頭で扱いがあります |

- Amazon などでは 17,000 円前後のものが多く、割高です。
- 本体だけの Tab5（C145）にはバッテリーが付いていません。持ち歩くなら NP-F550 互換（7.4V）のバッテリーを別に用意してください。USB-C 給電だけでも動きます。
  - バッテリーの例：[NLC NP-F570 / NP-F550 互換バッテリー（Amazon）](https://www.amazon.co.jp/dp/B006OHPQA2)。ソニーのビデオカメラ用と同じ NP-F 型のリチウムイオン電池（7.2〜7.4V）を選んでください。
- あわせて microSD カード（**必須**・32GB 以下・FAT32）と、データ通信対応の USB-C ケーブルを用意してください。
- 値段や在庫は変わるので、買う前にお店のページで確認してください。

## はじめての書き込み（ブラウザだけ）

パソコンの **Chrome / Edge**（Windows / Mac）で次のページを開き、Tab5 を USB でつないで「書き込む」を押すだけです。ソフトのインストールは不要です。

**▶ https://xcygnus764.github.io/Bluetti-Tab5/flash-tool.html**

スマホ・Safari・Firefox は非対応です。ページで「通常版 (release)」を選び（テスターは合言葉で「検証版 (beta)」を解除）、Tab5 を USB でつないで「接続して書き込む」を押します（ポート選択は最初の1回だけ）。書き込んでも登録済みの号機・Wi-Fi などの設定は残ります（ウェイクワードのアイリスだけは、保存位置が変わるため書き込み後にもう一度登録してください）。一度書き込めば、次からは本体の Wi-Fi 経由 OTA（SETTINGS → FIRMWARE → CHECK → UPDATE NOW）や SD カードで更新できます。

書き込み中にポート選択が **2回** 出ることがありますが、どちらも **同じ Tab5 のポート** を選べば大丈夫です（ESP32-P4 の仕様で、書き込み中に USB がつなぎ直されるため）。

### 対応機種

○ 対応（動作確認済み）／ △ 一部対応・未確認／ × 非対応

| 機種 | 対応 | 備考 |
|---|:---:|---|
| **AORA シリーズ** | | |
| AORA10 | ○ |  |
| AORA30mini | ○ |  |
| AORA30 V2 | ○ |  |
| AORA80 | ○ |  |
| AORA100 | ○ |  |
| AORA100mini | ○ |  |
| AORA100 V2 | ○ |  |
| AORA200 V2（Elite 200 V2） | ○ | Elite 200 V2 で確認（同じ機種） |
| AORA300（Elite 300） | ○ |  |
| **AC シリーズ** | | |
| AC2A | ○ |  |
| AC50B | ○ |  |
| AC60 | ○ | 拡張B80対応（台数で容量） |
| AC60P | ○ | 拡張B80P対応（台数で容量） |
| AC70 | ○ |  |
| AC180 | ○ |  |
| AC200L | ○ | 拡張B300K対応（パック切替） |
| AC240 | ○ |  |
| **その他** | | |
| Apex 300 | ○ |  |
| EB3A | ○ | LED操作OK／CELL画面は非対応 |
| FridgePower | × | 未対応 |
| Handsfree 1 | ○ |  |
| Handsfree 2 | ○ |  |
| Pioneer Na | ○ |  |
| **充電器** | | |
| Charger 1 | ○ | 走行充電器。号機への W・V・A と車のバッテリー電圧を表示、出力・静音の ON/OFF |
| Charger 2 | ○ | 走行充電器。ソーラー・車のバッテリー・PPS（CHGポート）・BLUETTI電池の W・V、車の電圧と D+ ON/OFF（エンジン稼働）、システム・静音の ON/OFF、充電電圧（12.0〜56.0V）・最大 W（1〜1200W）の設定、逆充電（オン/オフ・モード・充電補填 100〜800W） |

上記以外でも、同じ通信方式（暗号化前の旧世代機を含む）なら動く可能性がありますが未確認です。

同時に接続できる号機は、Tab5 の無線チップ（ESP32-C6）のファームで変わります。標準版なら **3台**、8台版なら **8台** です。どちらも SETTINGS → FIRMWARE の C6 RADIO 画面から書き込めて、いつでも切り替えられます。CoreS3 子機を足すとさらに **5台** 増えます（最大13台）。

## Display Plus Home（大画面で見る）

iPad・タブレット・スマホのブラウザで開く大画面です。**Homeコード**（寄付の合計が3,000円以上の方へのお礼）が必要です。

| メイン | 月のグラフ | セル |
|---|---|---|
| ![Home](docs/home-main.jpg) | ![月のグラフ](docs/home-month.jpg) | ![セルの電圧](docs/home-cell.jpg) |

（数値は見本です）

- **使い方のページ**：<https://xcygnus764.github.io/Bluetti-Tab5/home.html>
- **アプリ**：自宅で使うだけなら不要です。外から見るときだけ、スマホやタブレットに Tailscale を入れます。
- **開き方**：Tab5 と同じ Wi-Fi につなぎ、`http://bluetti.local/home` を開いて「ホーム画面に追加」します（Tab5 の 設定 → ネットワーク → Display Plus Home に QR があります）。
- **できること**：全部の号機の残量（% と Wh）・入出力（AC / DC 別）・温度・今日の電力量。AC / DC、LED（ライトのある機種）、照明、Tapo の操作。
- **自動ルールと Tab5 の設定**：「ルール」で自動ルールを、⚙ で Tab5 の明るさ・音量・タッチ・号機の名前の変更と更新ができます（自宅の Wi-Fi のみ）。
- **グラフ**：「今日の残量」を押すと、日・月・年のグラフと一覧表を見られます（残量・入出力・電力量・温度・電圧・電流）。
- **セル**：右上の「セル」で、号機と拡張パックのセル電圧と、最高・最低の差を見られます（出る内容は機種で変わります）。

### 外から見る：Display Plus Gate（試作）

自宅に M5Stack CoreS3 を1台置くと、外出先からも同じアイコンで Home を見られます。ルーターの設定はいりません。

1. CoreS3 を Tab5 の USB-A につなぎ、設定 → ネットワーク → Display Plus Home →「外からも見る」で書き込みます（CoreS3 の今のプログラムは消えます）。
2. CoreS3 の画面の QR をスマホで読み、Tailscale（無料の VPN）にログインします。Wi-Fi は Tab5 から自動で届きます。
3. 見る側の iPad やスマホに Tailscale アプリを入れ、同じアカウントでオンにします。

- 外からは**見るだけ**です。AC / DC などの操作はできません。自宅では今までどおり操作できます。
- 先に自宅で一度 `http://bluetti.local/home` のアイコンを開いておいてください。
- Tab5 が2台以上あるとき：同じ Wi-Fi なら Gate は1台で足ります（`http://display-plus/` を開くと、どの Tab5 を見るか選べます）。違う Wi-Fi なら、Tab5 ごとに Gate を1台ずつ用意します。
- Tailscale のアカウントは、使う人ごとに作ってください。管理画面で `display-plus` の「Disable key expiry」を選ぶと、ログインが切れません。
- CoreS3 は電源につないだまま、Tab5 の Bluetooth が届く場所に置きます。
- VPN の部分は有志のソフト [MicroLink](https://github.com/CamM2325/microlink) で、Tailscale 公式ではありません。

## 4台以上つなぐ：CoreS3 子機

M5Stack CoreS3 を Tab5 の USB-A につなぐと子機になり、同時に使える号機が子機の分 **5台** 増えます（Tab5 直結は C6 の標準版で 3、8台版で 8。合計で最大13台）。
設定はすべて Tab5 で行います。同時接続の安定性は確認中です。


**PC がなくても、Tab5 だけで子機を作れます**（2026-12-18 のリリース版から）：

1. CoreS3 を Tab5 の USB-A に、**データ通信対応の** USB A–C ケーブルでつなぐ
2. Tab5 を Wi-Fi につなぎ、DEVICE 画面の下の **CORES3** の欄を押す
3. 「v3 を書く」→「書き込む」を押す（CoreS3 に入っている今のプログラムは消えます）。違うプログラムが出ているときは「ほかのプログラム」を押して「CoreS3：子機」を選びます
4. `Done. The sub unit is running.` と出たら完了

- `CoreS3 not found` と出たら、CoreS3 のリセットボタンを緑の LED がつくまで約3秒長押しして、もう一度書き込みます。
- 途中で失敗しても、もう一度書き込めばやり直せます。
- CoreS3 SE は対応見込みです（未確認）。
- PC から書き込む方法とソースは [Display_Plus_Sub_Unit_CoreS3](https://github.com/xcygnus764/Display_Plus_Sub_Unit_CoreS3) にあります。

## iPhone のテザリングを触らずに起こす（サイレントSiri／ボイスSiri）

USB の Bluetooth ドングルを Tab5 の USB-A に挿すと、Tab5 が iPhone の Siri に「インターネット共有をオンにして」と頼めます。
頼み方は2通りあり、どちらも「設定 → ネットワーク」の中にあります。

| | サイレントSiri | ボイスSiri |
|---|---|---|
| 頼み方 | Bluetooth で**無音** | Bluetooth スピーカーから**声を流す** |
| 使う場面 | ふだん。iPhone はロックしたままでよい | CarPlay 中など、サイレントSiri で頼めないとき |
| 必要なもの | ドングル | ドングルと Bluetooth スピーカー、自分の声の「ヘイSiri」 |

### サイレントSiri

1. 「設定 → ネットワーク → Wi-Fi・テザリング」の「スマホの Wi-Fi」に、iPhone の Wi-Fi とパスワードを登録
2. 「設定 → ネットワーク → サイレントSiri」で「サイレントSiriを使う」をオン
3. 「iPhone とのペアリング」を開き、iPhone の Bluetooth 画面を開いたまま、Tab5 の一覧で iPhone を選ぶ
4. 「共有をオン」で試し、うまくいったら「自動で Siri を呼ぶ」「家に着いたら共有をオフ」をオン

### BTスピーカーとボイスSiri

CarPlay 中は、車が iPhone の音を受け持つため、サイレントSiri では頼めません。代わりに、Bluetooth スピーカーから「ヘイSiri」を流して iPhone 自身のマイクに聞かせます。

1. 「設定 → ネットワーク → BTスピーカーとボイスSiri」を開く
2. 「スピーカー」→「スピーカーを探す」で、ペアリング待ちにしたスピーカーを選ぶ
3. 「『ヘイSiri』の録音」で、iPhone に声を登録した本人が「ヘイSiri」とだけ録音する（続きの「インターネット共有をオンにして」は機械の声が話します）
4. スピーカーと iPhone を近くに置き、「今すぐ流す」で Siri が反応するか試す
5. 「CarPlay中に自動で共有オン」をオン。サイレントSiri で頼めなかったときだけ、自動で流します（続けて最大3回）

- 自動で流すには、「サイレントSiri」のページの「サイレントSiriを使う」と「自動で Siri を呼ぶ」もオンにしてください。
- 「音声案内もスピーカーから」をオンにすると、音声案内も Bluetooth スピーカーから流れます。つながっていないときは Tab5 から話します。
- 「スピーカーを眠らせない」は、つないだまま4分ごとに無音を再生し、節電で電源が切れるのを防ぎます。スピーカーの電池は減ります。スピーカーによっては、それでも切れることがあります。
- 録音は SD カードの `VOICE` フォルダーにだけ残り、ログや設定のバックアップには入りません。
- 音量はスピーカー側で調整してください。大きすぎて音が割れると、Siri に通りにくくなります。

### 共通の注意

- ドングルは **エレコム LBT-UAN06C2** で確認しています。iPhone は、ロック中の Siri を許可しておいてください。
- 自動のオン・オフは試験中の機能です。通話中は頼みません。
- 自宅で「オフにして」と頼んだあとは、本当に切れたかを確かめます。まだオンなら最大 3 回頼み直し、結果（オフ確認／まだオン／不明）を `EVENTS.TXT` に残します。
- 機械の声は Open JTalk と HTS Voice "Mei"（CC BY 3.0）で作りました。詳しくは [`ota/voice/README.md`](ota/voice/README.md)。

## どのガイドを読めばいい？

| あなた | 読むもの | 書き込み方法 |
|---|---|---|
| とにかく使いたい（プログラムの知識なし） | **`BLUETTI-Tab5-easy-guide.pdf`**（かんたんガイド） | PC の Chrome / Edge で書き込みページを開くだけ（下記）。以降は Wi-Fi の OTA |
| プログラムを変更したい・開発環境がある | **`BLUETTI-Tab5-advanced-guide.pdf`**（上級者向けガイド） | ESP-IDF v5.4.5 でビルドして書き込み。OTA 配信・ブラウザ書き込みの作り方も記載 |
| 不具合や未対応機種の調査に協力する | **`BLUETTI-Tab5-log-guide.pdf`**（ログの取り方ガイド） | — |
| 設定メニューの項目を確認したい | **`BLUETTI-Tab5-settings-guide.pdf`**（設定ガイド） | — |

ファイル名をクリックし、右上のダウンロードボタン（↓）でダウンロードできます。

> ブラウザ書き込みと OTA 更新では、登録号機や設定は消えません。万一チップを完全消去した場合も、SD カードに設定があれば起動時に自動で復元されます。

## 動作確認済み

- 本体：M5Stack Tab5（ESP32-P4、横向き 1280×720）。電池は **NP-F550**（2S Li-ion 7.4V / 2000mAh・着脱式）。「Tab5 Kit（K145）」は電池付属、本体のみの「Tab5（C145）」は別途購入が必要。USB 給電でも動作
- ポータブル電源：上の「対応機種」の表を参照
- PC：Windows 11
- 無線：ESP32-C6（esp-hosted / SDIO）経由の BLE 接続と Wi-Fi STA
- Wi-Fi / Siri：iPhone のテザリング経由で、ショートカット（Siri）からの AC / DC 操作と状態の読み上げ、`bluetti.local` の操作ページ・`/stats`・`/settings`・`/sd`、Siri ショートカット追加用 QR コード（画面と Web）
- 書き込み：ブラウザ書き込み（esptool-js、GitHub Pages の `flash-tool.html`。ポート選択は1回・書き込み後そのままログ表示、release / beta / CoreS3 を1ページで切替、検証版は合言葉で保護）
- SDブート：大きな body（`ota_0`）＋小さなアップデーター（`factory`）の構成。アップデーターがブート選択画面（通常起動／SD カード更新／USB カードリーダー）を持ち、body が1つでも文鎮化しない（アップデーターが常にフォールバック）。メニューは15秒放置で自動的に通常起動
- OTA（Wi-Fi 経由のファームウェア更新）：GitHub の版情報を確認し、本体の FIRMWARE 画面から更新。body は1スロットなので、新しい版をダウンロードして SD（`/sdcard/DP/BODY.BIN`）に保存し、再起動してアップデーターが書き込む方式。新しい版のときだけ提案、設定は保持。release / beta の2チャンネル
- microSD カード：設定の自動バックアップと、書き込み後の自動復元（欠けたキーのみ補完）、設定画面の BACKUP NOW / RESTORE、1分ごとの CSV 記録、`/stats` の統計グラフ（日・月・年）
- 周りの明るさに合わせて画面の色（暗い背景）と明るさを自動で切り替え（Tab5 のカメラを明るさセンサーとして使用。設定 → 明るさの切り替え）
- 画面上部のスライドで明るさ調整、Tab5 本体の電池残量・充電状態・実測電流（mA、INA226）の表示、ビープ音と音量調整
- Tab5 本体の充電 ON/OFF スイッチ（SETTINGS 画面、長押しで切替・既定オン）。急速充電の入力電流を上げても動作中は本体消費のぶん純充電が少なめになります
- 調査用の記録：レジスタ調査（REG DUMP → `REGDUMPn.TXT`）、操作の履歴（`EVENTS.TXT`）、再起動の時刻と理由（`BOOT.TXT`）。`bluetti.local/sd` から取り出し
- 残り時間（LEFT / FULL、本体計算値＋自前推定）、電池の電圧と W（CELL）、電池温度、機種からの定格容量の自動設定（AUTO）、拡張バッテリー容量の加算
- 拡張バッテリー（B300 / B300K / B500K など）対応：CELL 画面で内蔵・拡張パックを切り替えて個別のセル・型番を表示。容量設定の「AUTO SUM」で接続中の拡張パックを自動合計して EXP に入力（AC200L など V1 系の拡張対応機）
- CELL 画面：セルごとの電圧をバーで表示（パック電圧・最高／最低セル・PACK 切替）
- V2（AORA）設定：充電上限・放電下限・充電モード・パワーリフティング・画面消灯時間・ECO（AC/DC）を本体の CONFIG 画面から設定
- 温度サンプリング（`TEMPLOGn.TXT`）：温度候補レジスタの常時記録（インバーター温度と電池温度の切り分け調査用）
- 外部照明（Grove - MOSFET を Port.A に接続、G53 で PWM 調光）：`bluetti.local` と Siri「明るさ0〜10」

同じ世代（暗号化 V2 プロトコル）の他の機種でも動く可能性がありますが、未確認です。

## ファイル構成

| パス | 内容 |
|---|---|
| `flash-tool.html` | ブラウザ書き込みページ（統合版・esptool-js。release / beta / CoreS3 を切替、検証版は合言葉） |
| `c6-tool.html` | Tab5 の C6（無線チップ）の吸い出し・書き戻し（ESP32 ダウンローダー使用、試験中） |
| `BLUETTI-Tab5-easy-guide.pdf` | かんたんガイド（書き込みと使い方） |
| `BLUETTI-Tab5-advanced-guide.pdf` | 上級者向けガイド（開発環境・ビルド・配布ファイルの作り方を含む） |
| `BLUETTI-Tab5-voice-guide.pdf` | 音声ガイド（音声入力・音声案内：キーの作り方・話し方・コマンド） |
| `BLUETTI-Tab5-log-guide.pdf` | ログの取り方ガイド（レジスタ調査・操作履歴・再起動履歴の取り出し方） |
| `BLUETTI-Tab5-settings-guide.pdf` | 設定ガイド（設定メニュー構成と各項目の説明・全サブメニュー。`scripts/make_settings_guide.py` で生成） |
| `main/main.cpp` | 本体プログラム（画面・タッチ・電力量・統計・設定・SD・音） |
| `main/bluetti_crypto.*` | BLUETTI の V2 暗号ハンドシェイク |
| `main/bluetti_ble.*` | BLE 接続・Modbus レジスタ読み書き・V2 設定の読み書き |
| `main/bluetti_ota.*` | OTA（版の確認・ダウンロード・SD へ保存してアップデーターで適用） |
| `main/bluetti_relay.*` / `relay_proto.h` | CoreS3 子機との USB 通信 |
| `main/bluetti_subfw.*` / `rom_flash.h` / `ota/cores3/` / `ota/cores3-gate/` | Tab5 から CoreS3 への書き込み（子機・Display Plus Gate など）と、その配信ファイル |
| `main/bluetti_web.*` | Wi-Fi 時の HTTP サーバー・Siri API・QR |
| `main/bluetti_sound.*` / `bluetti_backup.*` / `bluetti_wifi.*` | 音／SD バックアップ・復元／Wi-Fi・NTP |
| `flash-tool.html` / `manifest-*.json` / `ota/` | ブラウザ書き込みページと OTA 配信ファイル |
| `updater/` | `factory` スロットで動くアップデーター（ブート選択・SD 更新・USB カードリーダー）。別プロジェクトで `partitions.csv` を共有 |
| `scripts/merge_bin.py` / `scripts/make_guides.py` | 書き込み用の1ファイルを作る／ガイド PDF を生成 |
| `CMakeLists.txt` / `sdkconfig.defaults` / `partitions.csv` | ビルド設定（`partitions.csv` は SDブート構成：`factory` アップデーター＋`ota_0` body） |

## ビルド（概要）

ESP-IDF v5.4.5 のターミナルで:

```
idf.py set-target esp32p4
idf.py build
idf.py -p COMxx flash monitor
```

ビルドのたびに EasyLoader 用の `build/bluetti-tab5-merged.bin` が自動生成されます。

OTA を使う場合は、menuconfig で mbedTLS の hardware AES をオフ（ソフトウェア AES）、Memory allocation strategy を External SPIRAM にします（内部 RAM 不足で TLS が失敗するのを防ぐため。`sdkconfig.defaults` に記録済み）。版の番号はビルドのたびに自動で付きます。新しい版の配信は、ビルドした `build/bluetti-tab5.bin` を `ota/<channel>/` に置いて `latest.txt` を更新します。詳しくは上級者向けガイドを参照してください。

## 注意

- 非公式ツールです。BLUETTI 社・M5Stack 社とは関係ありません。使用は自己責任でお願いします。
- M5Stack Tab5 の電池は **NP-F550**（2S Li-ion 7.4V / 2000mAh、着脱式）です。本体のみ版（C145）は別途購入が必要。動作温度は 0〜40℃ で、夏の高温になる車内などに放置しないでください（発火・膨張のおそれ）。使わないときは電池を外して涼しい場所で保管してください。
- 電力量・残量の値は、数秒ごとの読み取りから計算した目安です。
- デコンパイルした BLUETTI アプリのソースはコミットしていません（レジスタ番号・意味のみ参照）。

## ライセンス

- **個人の利用など、非商用なら無料**で使えます。改造や、非商用での再配布もできます（[`LICENSE`](LICENSE)：PolyForm Noncommercial 1.0.0）。
- **販売など、商用での利用はできません**。希望する場合は、事前に制作者へ相談してください。
- SNS・ブログ・動画での紹介は自由です。大歓迎です。
- 流用したソフト・フォントなどは、それぞれ元のライセンスのままです（[`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md)）。

## クレジット

- 通信と暗号化の処理は [nicpottier/bluetti-esp32-controller](https://github.com/nicpottier/bluetti-esp32-controller)（MIT License）を移植した CoreS3 版からの移植です。
- 画面・タッチ・音・SD・RTC・電池は espp の M5Stack Tab5 BSP、BLE は NimBLE、Wi-Fi / BLE トランスポートは esp-hosted / esp_wifi_remote を使っています。
- 書き込みソフトは M5Stack の EasyLoader Packer（esptool 内蔵）で作成しています。
- 画面フォント：Montserrat、M PLUS 1p（どちらも SIL Open Font License）。音声案内：VOICEVOX:ずんだもん。ガイド PDF は `scripts/make_guides.py` で生成（フォントは IPAゴシック、IPA フォントライセンス）。
- ブラウザ書き込み（`flash-tool.html`）は esptool-js を使用。
