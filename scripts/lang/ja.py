# English UI text -> Japanese. Format specifiers must stay the same and in order.
JA = {
# opening / common
"tap to close": "タップで閉じる",
"OFF": "オフ", "ON": "オン", "COOL": "白色", "WARM": "暖色", "SOS": "SOS", "LOW": "弱", "HIGH": "強",
"LIGHT %s request": "ライト %s 要求中",
"%s %s request": "%s %s 要求中",
"disconnected": "切断", "changed": "変更",
"AC is %s": "AC は %s", "DC is %s": "DC は %s", "LIGHT is %s": "ライトは %s",
"station": "号機", "screen": "画面",
"SET CLOCK": "時計の設定",
"UNIT": "号機", "STATS": "統計", "SETUP": "設定", "LIGHT": "ライト", "DEVICE": "機器",
"NEW FW": "新しい版",
# Charger 2 / 1
"Unit %d  Charger 2": "%d号機  Charger 2",
"CONN": "接続中", "STATION %d%%": "号機 %d%%", "NO STATION": "号機なし",
"SOLAR": "ソーラー", "CAR BATTERY": "車のバッテリー", "CHARGER": "充電器",
"set %.1f V": "設定 %.1f V", "max %d W": "最大 %d W",
"TO STATION": "号機へ", "charging": "充電中", "discharging": "放電中", "idle": "待機",
"BATTERY PORT": "バッテリー端子",
"POWER": "電源", "SILENT": "静音",
"REVERSE ON": "逆充電 オン", "REVERSE OFF": "逆充電 オフ", "REVERSE --": "逆充電 --",
"TRICKLE": "トリクル", "PULSE": "パルス", "TOP-UP": "補充電",
"view only (BLUETTI app)": "表示のみ（BLUETTIアプリで変更）",
"Unit %d  Charger 1": "%d号機  Charger 1",
"FAULT": "異常", "WORKING": "動作中", "STANDBY": "待機中",
"12V lead": "12V 鉛", "24V lead": "24V 鉛",
"mode: CUSTOM": "モード：カスタム", "mode: AUTO": "モード：自動",
"fault %d": "異常 %d",
"TOTAL  IN %.1f kWh   OUT %.1f kWh": "累計  入力 %.1f kWh   出力 %.1f kWh",
"OUTPUT": "出力", "TYPE  >": "タイプ  >",
"CHARGER 1  TYPE": "CHARGER 1 タイプ",
"Pick the reading that matches the BLUETTI app. Tap a row to switch A / B.": "BLUETTIアプリと同じ値になる方を選んでください。行をタップで A / B 切替。",
"STATION POWER": "号機への電力", "32-BIT ORDER": "32ビットの並び", "PORTS": "ポート",
"< BACK": "< 戻る",
# dashboard
"CHG": "充電", "DISCHG": "放電", "IDLE": "待機",
"Unit %d  %.14s": "%d号機  %.14s",
"FULL": "満充電まで", "LEFT": "残り", "REMAIN": "残量",
"AC IN": "AC 入力", "DC IN": "DC 入力", "TEMP": "温度", "AC OUT": "AC 出力", "DC OUT": "DC 出力",
"HOUR": "直近1時間", "TOTAL": "累計", "CELL": "セル", "IN": "入力", "OUT": "出力",
"IN %s": "入力 %s", "OUT %s": "出力 %s", "CELL >": "セル >", "LED": "LED",
"needs the CoreS3 sub unit or the C6 update": "CoreS3 サブユニットか C6 の更新が必要です",
"units 9-13 need the CoreS3 sub unit": "9〜13号機には CoreS3 サブユニットが必要です",
"all slots in use": "空きがありません",
"  (offline)": "  （未接続）", "offline": "未接続", "PACK": "パック",
"CELL VOLTAGE (V)": "セル電圧 (V)",
"AVG %d.%03d V  -  auto-zoom": "平均 %d.%03d V  -  自動拡大",
"MAX = green   MIN = amber   AVG = line": "最大＝緑   最小＝橙   平均＝線",
"This model reports only the highest and lowest cell.": "この機種は最高と最低のセルだけを報告します。",
"HIGHEST  %d.%03d V": "最高  %d.%03d V", "LOWEST   %d.%03d V": "最低  %d.%03d V",
"No cell data for this model yet.": "この機種のセル情報はまだありません。",
"Pack figures are shown on the right.": "パックの値は右に出ています。",
"SPREAD  (MAX - MIN)": "ばらつき（最大－最小）",
"OK": "正常", "CHECK": "確認", "cell %d": "セル %d", "MAX": "最大", "MIN": "最小",
"CURRENT": "電流", "CELL IN": "セル 入力", "CELL OUT": "セル 出力", "PACK SOC": "パック SOC",
# overview
"ALL UNITS": "全号機",
"tap a card to switch, swipe for the other page": "カードをタップで切替、横にスワイプで次のページ",
"Unit %d": "%d号機", "+ ADD UNIT": "+ 号機を追加", "(empty)": "（空き）",
"Unit %d  %.23s": "%d号機  %.23s",
"BUSY?": "使用中?", "CONNECTING": "接続中",
"TO STATION  %s": "号機へ  %s",
# light
"EXT LIGHT %d": "外部ライト %d",
"EXTERNAL  -  12V MOSFET": "外部ライト  -  12V MOSFET",
"DIM   %d / 10": "明るさ   %d / 10",
"BUILT-IN LED  -  Unit %d": "内蔵LED  -  %d号機",
# clock
"YEAR": "年", "MONTH": "月", "DAY": "日", "SAVE": "保存",
# wifi
"Connected: %s  (%s)": "接続中：%s  (%s)",
"Connecting to %s ...": "%s に接続中...",
"Failed: %s  (check password)": "失敗：%s（パスワードを確認）",
"Not connected": "未接続", "scanning...": "検索中...", "tap SCAN": "検索 をタップ",
"AP: %s": "AP：%s", "(password)": "（パスワード）", "AP: (none)": "AP：（なし）",
"WI-FI": "Wi-Fi",
"Wi-Fi stack unavailable.": "Wi-Fi が使えません。",
"The ESP32-C6 co-processor firmware reports BLE-only;": "ESP32-C6 のファームが Bluetooth 専用です。",
"a C6 (esp-hosted) firmware update is needed for Wi-Fi.": "Wi-Fi には C6 (esp-hosted) の更新が必要です。",
"SCAN": "検索", "BACK": "戻る", "(none)": "（なし）", "SHOW": "表示", "CONNECT": "接続", "FORGET": "削除",
# siri / web
"WEB": "ブラウザ",
"Open in a browser:": "ブラウザで開く：",
"or  http://bluetti.local/": "または  http://bluetti.local/",
"Wi-Fi not connected (see WI-FI screen)": "Wi-Fi 未接続（Wi-Fi 画面を見てください）",
"Add the Siri shortcut:": "Siri ショートカットを追加：",
"(QR failed)": "（QR を作れません）",
"Scan this QR with the iPhone camera": "iPhone のカメラでこの QR を読む",
"-> Add Shortcut": "→ ショートカットを追加",
"   AC/DC, level, switch unit": "   AC/DC、残量、号機の切替",
# backup
"No SD card": "SD カードがありません", "Backed up to SD": "SD に保存しました",
"No backup on SD": "SD に保存がありません", "Nothing to restore": "戻すものがありません",
"Restored %d - rebooting...": "%d 件戻しました - 再起動します...",
"Checking...": "確認中...",
# firmware
"FIRMWARE UPDATE": "ファームウェア更新",
"Current: %s   release build / beta channel": "現在：%s   リリース版の本体 ／ ベータ版を確認中",
"Current: %s   release build / release channel": "現在：%s   リリース版",
"Current: %s   beta build / beta channel": "現在：%s   ベータ版",
"Current: %s   beta build / release channel": "現在：%s   ベータ版の本体 ／ リリース版を確認中",
"Beta version: %s - press UPDATE to switch": "ベータ版 %s があります。「今すぐ更新」で切り替え",
"Release version: %s - press UPDATE to switch": "リリース版 %s があります。「今すぐ更新」で切り替え",
"Current: %s   (%s channel)": "現在：%s   （%s チャンネル）",
"Wi-Fi not connected - connect first (SETTINGS -> WI-FI)": "Wi-Fi 未接続です。先に接続してください（設定 → Wi-Fi）",
"Checking GitHub...": "GitHub を確認中...",
"Up to date.": "最新です。",
"Update available: %s": "新しい版があります：%s",
"Updating... %d%%  (do not power off)": "更新中... %d%%（電源を切らないで）",
"Done - restarting...": "完了 - 再起動します...",
"Error: %s": "エラー：%s",
"Press CHECK to look for a new version.": "「確認」で新しい版を探します。",
"Last update failed to start and was undone. Please try again.": "前回の更新は起動できず、元に戻しました。もう一度試してください。",
"UPDATE NOW": "今すぐ更新",
"Keeps your registered units and settings. If an update ever fails to": "登録した号機と設定はそのまま残ります。",
"boot, the Tab5 falls back to the current firmware automatically.": "更新後に起動できないときは、自動で今の版に戻ります。",
"DOWNGRADE": "前の版へ",
"C6 RADIO": "C6 無線チップ",
"GitHub: %s": "GitHub：%s",
"1/2  Downloading...": "1/2  ダウンロード中...",
"2/2  Writing to the C6...  (do not power off)": "2/2  C6 に書き込み中...（電源を切らないで）",
"Done. Restarting the Tab5...": "完了。Tab5 を再起動します...",
"Wi-Fi not connected (SETTINGS -> WI-FI)": "Wi-Fi 未接続（設定 → Wi-Fi）",
"Press CHECK.": "「確認」を押してください。",
"Ready to write %s.": "%s を書き込めます。",
"Units disconnect now. The Tab5 restarts by itself when it is done.": "号機の接続が切れます。終わると Tab5 は自動で再起動します。",
"Write the C6 firmware? Keep a USB downloader at hand the first time.": "C6 のファームを書き込みますか？ 初回は USB ダウンローダーを手元に。",
"YES, WRITE": "書き込む", "CANCEL": "やめる", "WRITE AGAIN": "もう一度書く", "WRITE %s": "%s を書く",
"The C6 chip carries Wi-Fi and Bluetooth. Factory firmware: 3 units, this one: 8.": "C6 は Wi-Fi と Bluetooth のチップです。工場出荷版は3台まで、この版は8台。",
"Registered units and settings stay. Units reconnect after the restart.": "登録した号機と設定は残ります。再起動後に号機はつなぎ直します。",
"If the C6 does not start afterwards, write it again with a USB downloader": "そのあと C6 が起動しないときは、USB ダウンローダーで書き直すか",
"(M5Stack ESP32 Downloader), or put the factory firmware back the same way.": "（M5Stack ESP32 Downloader）、同じ方法で工場出荷版に戻してください。",
"FIRMWARE VERSIONS": "ファームウェアの版",
"Current: %s   (beta)": "現在：%s   （beta）",
"Loading recent versions...": "最近の版を読み込み中...",
"Could not load the version list.": "版の一覧を読めませんでした。",
"RETRY": "もう一度",
"No recent versions published yet.": "公開された版はまだありません。",
"Tap a version to install it. Older = downgrade.": "版をタップで入れます。古い版＝前に戻す。",
"%s   (now)": "%s   （今）", "%s   (latest)": "%s   （最新）",
"Install %s ?": "%s を入れますか？", "INSTALL": "入れる",
# settings
"SETTINGS": "設定",
"UNIT PASSWORD  (set) >": "号機のパスワード（設定済）>",
"UNIT PASSWORD >": "号機のパスワード >",
"OUTSIDE TEMP  %.1fC >": "外気温  %.1f℃ >",
"OUTSIDE TEMP  (set) >": "外気温（設定済）>",
"OUTSIDE TEMP >": "外気温 >",
"SCREEN BRIGHTNESS": "画面の明るさ", "BEEP VOLUME": "操作音の音量",
"SCREEN SLEEP  (touch wakes)": "画面オフ（タッチで点灯）", "NEVER": "しない",
"NETWORK, CLOCK, STORAGE & SIRI": "ネットワーク・時計・保存・Siri",
"WI-FI  >": "Wi-Fi  >", "CLOCK  >": "時計  >", "not set": "未設定",
"SD CARD": "SD カード", "%u MB free": "空き %u MB", "not detected": "見つかりません",
"SIRI / QR  >": "Siri / QR  >", "shortcut + web": "ショートカット＋Web",
"CHG ON": "充電 オン", "CHG OFF": "充電 オフ", "hold to toggle": "長押しで切替",
"BACKUP NOW": "今すぐ保存", "RESTORE": "元に戻す",
"AUTO DIM ON >": "夜間減光 オン >", "AUTO DIM OFF >": "夜間減光 オフ >",
# outside temp
"Saved - temperature in a moment": "保存しました - まもなく気温が出ます",
"Not found / no internet": "見つからないか、ネットにつながっていません",
"Connect Wi-Fi first": "先に Wi-Fi につないでください",
"Enter 7 digits": "7桁で入れてください",
"Looking up...": "調べています...",
"OUTSIDE TEMP": "外気温",
"Weather at home, by postal code": "自宅の天気（郵便番号で）",
"Not set": "未設定",
"Now %.1f C  (%d min ago)": "現在 %.1f℃（%d 分前）",
"Set - waiting for the first reading": "設定済 - 最初の値を待っています",
"Home Wi-Fi: %s": "自宅の Wi-Fi：%s",
"any": "指定なし", "SET": "設定", "REMOVE": "削除", "hold": "長押し", "Removed": "削除しました",
"Map / details: web page /weather": "地図・詳細：Web ページ /weather",
# auto dim
"AUTO DIM  (NIGHT)": "夜間減光",
"ENABLED - tap to turn OFF": "オン - タップでオフ",
"DISABLED - tap to turn ON": "オフ - タップでオン",
"DIM BRIGHTNESS": "減光時の明るさ",
"DIM FROM (hour)": "減光の開始（時）",
"DIM TO (hour)": "減光の終了（時）",
"In the window: dim level.  Outside: normal level.": "時間内は減光、時間外はふだんの明るさ。",
"The top-bar slide adjusts the level showing now.": "上の帯のスライドで、今の明るさを変えられます。",
# stats
"by hour": "時間ごと", "by day": "日ごと", "by month": "月ごと",
"Unit %d    %s": "%d号機    %s",
"SOC (%%)  -  %s": "残量 (%%)  -  %s",
"POWER  IN / OUT (avg W)  -  %s": "電力  入力 / 出力（平均 W）  -  %s",
"ENERGY (Wh)": "電力量 (Wh)",
"%s  IN %s  OUT %s": "%s  入力 %s  出力 %s",
"PEAK IN %dW  OUT %dW  MIN SOC %d%%": "最大 入力 %dW  出力 %dW  最低残量 %d%%",
# BT password
"Please wait...": "お待ちください...",
"The unit is not connected.": "号機がつながっていません。",
"The password must be exactly 6 characters.": "パスワードは6文字ちょうどにしてください。",
"Password removed.": "パスワードを消しました。",
"Password saved. Use it in the BLUETTI app too.": "保存しました。BLUETTIアプリでもこのパスワードを使います。",
"Wrong password.": "パスワードが違います。",
"Too many wrong entries. Wait 30 seconds.": "間違いが多すぎます。30秒待ってください。",
"Not changed. Check it in the BLUETTI app.": "変わりませんでした。BLUETTIアプリで確認してください。",
"No answer from the unit. Try again.": "号機から返事がありません。もう一度試してください。",
"BLUETOOTH PASSWORD": "Bluetooth パスワード",
"enter the password set in the BLUETTI app": "BLUETTIアプリで設定したパスワードを入力",
"enter the current password": "今のパスワードを入力",
"enter a new password (6 characters)": "新しいパスワード（6文字）を入力",
"password is set": "パスワード設定あり", "no password set": "パスワードなし",
"password status unknown": "パスワードの状態は不明",
"Unit %d  %.12s - %s": "%d号機  %.12s - %s",
"Hidden mode: the current password is not required.": "隠しモード：今のパスワードは不要です。",
"CHANGE": "変更", "SET PASSWORD": "パスワード設定",
"The password is stored in the unit and is shared with the BLUETTI app.": "パスワードは号機に保存され、BLUETTIアプリと共通です。",
"After a change, the app asks for the new password. Write it down.": "変えるとアプリが新しいパスワードを聞いてきます。メモしてください。",
"write it?": "書き込みますか？",
# CoreS3
"CORES3 SUB UNIT": "CoreS3 サブユニット",
"Sub unit: %s": "サブユニット：%s", "running": "動作中", "no answer": "応答なし",
"Program: v%d": "プログラム：v%d",
"1/4  Downloading...": "1/4  ダウンロード中...",
"2/4  Switching the CoreS3 to write mode...": "2/4  CoreS3 を書き込みモードに切替中...",
"3/4  Erasing...  (do not unplug)": "3/4  消去中...（抜かないで）",
"3/4  Writing...  (do not unplug)": "3/4  書き込み中...（抜かないで）",
"4/4  Checking what was written...": "4/4  書いた内容を確認中...",
"Done. The sub unit is running.": "完了。サブユニットは動いています。",
"Written. Waiting for the CoreS3 to start...": "書き込みました。CoreS3 の起動を待っています...",
"The sub unit is already running. No need to write.": "サブユニットはもう動いています。書き込みは不要です。",
"Ready to write v%d.": "v%d を書き込めます。",
"If it is interrupted, just start again: the write mode cannot be erased.": "途中で止まっても、やり直せば大丈夫です（書き込みモードは消えません）。",
"Erases the program now on the CoreS3. Write the sub unit program?": "CoreS3 の今のプログラムを消します。サブユニットのプログラムを書きますか？",
"WRITE V%d": "v%d を書く",
"Connect the CoreS3 to the Tab5 USB-A with a data cable. Any CoreS3 can be used.": "CoreS3 を Tab5 の USB-A にデータ用ケーブルでつないでください。どの CoreS3 でも使えます。",
"If it is not found: hold its reset button about 3 s until the green light comes on,": "見つからないときは、リセットボタンを緑のランプが点くまで約3秒長押しして、",
"then write again. If it does not start afterwards, press the reset button once.": "もう一度書いてください。そのあと起動しないときは、リセットボタンを1回押します。",
"Units on the CoreS3 disconnect while it is being written.": "書き込みのあいだ、CoreS3 経由の号機は切れます。",
# PRIUS (hidden)
"MY CAR: not registered - HOLD HERE to register this one%s%s%s": "マイカー：未登録 - ここを長押しでこの車を登録%s%s%s",
" (adapter only)": "（アダプターのみ）",
"MY CAR: not registered (wait for the adapter)": "マイカー：未登録（アダプター待ち）",
"this is my car": "マイカーです", "ANOTHER CAR": "別の車",
"VIN not checked (car off?) - adapter matches": "VIN 未確認（車がオフ？）- アダプターは一致",
"checking": "確認中",
"MY CAR: adapter%s%s%s - %s   (hold to forget)": "マイカー：アダプター%s%s%s - %s（長押しで解除）",
"PAIR": "ペア",
"pairing %d s: hold B on the stick": "ペアリング %d 秒：スティックの B を長押し",
"remote: %s": "リモコン：%s", "remotes: %d": "リモコン：%d",
"searching for the adapter": "アダプターを探しています",
"connecting": "接続中", "adapter OK": "アダプター OK",
"adapter resting / lent to the stick": "アダプター休止中 / スティックに貸出中",
"READY - live": "READY - 表示中", "car off": "車はオフ",
"READY - no reply %d s": "READY - %d 秒応答なし", "READY - reading": "READY - 読み取り中",
"Values appear while the car is READY.": "車が READY のあいだ値が出ます。",
"Adapter: NEXAS NexLink (or another BLE ELM327) in the OBD port.": "アダプター：OBD 端子の NEXAS NexLink（または BLE の ELM327）。",
"BLUETTI units keep first call on the radio.": "無線は BLUETTI の号機が優先です。",
"   m = internal resistance (mOhm)": "   m = 内部抵抗 (mΩ)",
# device screen
"REGISTERED  %d / %d   (scroll for more)": "登録済  %d / %d（スクロールで続き）",
"- empty -": "- 空き -",
"tap a unit on the right to add it": "右の号機をタップで追加",
"ENTER PASSWORD": "パスワード入力", "CONNECTED": "接続済",
"Another device may hold it (Display1, Charger 1, app). Hold the unit's power button to reset.": "ほかの機器（Display1、Charger 1、アプリ）がつかんでいるかも。号機の電源ボタン長押しでリセット。",
"SOC %d%%": "残量 %d%%",
"SETTINGS >": "設定 >",
"NEARBY\n(tap to register)": "近くの号機\n（タップで登録）",
"RESCAN": "再検索", "ADD: TAB5": "追加：Tab5", "ADD: CORES3": "追加：CoreS3", "ADD: AUTO": "追加：自動",
"All slots are in use. Forget a unit first.": "空きがありません。先に号機を1台削除してください。",
"Full. More units need the CoreS3 sub unit or the C6 update.": "満杯です。さらに追加するには CoreS3 サブユニットか C6 の更新が必要です。",
"Full. Units 9-13 need the CoreS3 sub unit on USB-A.": "満杯です。9〜13号機には USB-A の CoreS3 サブユニットが必要です。",
"registered": "登録済", "+ ADD": "+ 追加", "IN USE": "使用中",
"AUTO: CORES3 FIRST": "自動：CoreS3 優先", "AUTO: TAB5 FIRST": "自動：Tab5 優先",
"NO SD CARD": "SD カードなし",
# eco / config
"below": "未満", "for": "が続くと",
"ECO  -  Unit %d  %.16s": "エコ  -  %d号機  %.16s",
"turn the output off when it stays below the power for the time": "この電力未満がこの時間続いたら出力を切ります",
"AC OUTPUT": "AC 出力", "DC OUTPUT": "DC 出力",
"changes apply on the next sync": "変更は次の同期で反映されます",
"30 sec": "30秒", "1 min": "1分", "5 min": "5分", "never": "しない",
"STANDARD": "標準", "TURBO": "ターボ", "CUSTOM": "カスタム",
"CONFIG  -  Unit %d  %.16s": "設定  -  %d号機  %.16s",
"CHARGE LIMIT (stop charging at)": "充電の上限（ここで止める）",
"DISCHARGE FLOOR (stop output at)": "放電の下限（ここで出力停止）",
"CHARGING MODE": "充電モード",
"STANDARD / SILENT (quiet, slower) / TURBO (fastest)": "標準 / 静音（静か・遅め）/ ターボ（最速）",
"POWER LIFTING": "パワーリフティング",
"ECO SETTINGS >": "エコ設定 >", "SCREEN TIMEOUT": "号機の画面オフ",
"Unit %d  -  %.20s": "%d号機  -  %.20s",
"RATED CAPACITY (AUTO = model default)": "定格容量（自動＝機種の値）",
"RATED CAPACITY": "定格容量", "AUTO": "自動",
"EXP BATTERY (0 = none)": "拡張バッテリー（0＝なし）",
"SCAN...": "検索中...", "AUTO SUM": "自動合計",
"21000: %d packs, %d Wh": "21000：%d 個、%d Wh",
"PACKS  >": "パック  >",
"LINK: AUTO": "接続：自動", "LINK: TAB5": "接続：Tab5", "LINK: CORES3": "接続：CoreS3",
"now via CoreS3": "今は CoreS3 経由", "now via Tab5": "今は Tab5 経由", "not linked": "未接続",
"AC STANDBY POWER": "AC 待機電力", "DC STANDBY POWER": "DC 待機電力",
"RELINK": "再接続", "BT PASSWORD": "BT パスワード",
"CHARGE SETTINGS >": "充電の設定 >",
"Saved. Matching units now skip the prompt.": "保存しました。一致する号機はパスワード入力なしでつながります。",
"Cleared.": "消しました。",
"UNIT PASSWORD": "号機のパスワード",
"One password for all units  -  set": "全号機共通のパスワード  -  設定済",
"One password for all units  -  not set": "全号機共通のパスワード  -  未設定",
"Set the Bluetooth password your units share. A unit that uses it": "号機共通の Bluetooth パスワードを設定します。これを使う号機は",
"connects with no password prompt. Others still ask.": "入力なしでつながります。ほかの号機は今まで通り聞いてきます。",
"CLEAR": "消去",
"PACKS  -  Unit %d  %.12s": "パック  -  %d号機  %.12s",
"%d packs    %d Wh total": "%d 個    合計 %d Wh",
"MODEL": "機種", "ADDR": "番地", "VOLT": "電圧", "CURR": "電流", "pack": "パック",
"no networked packs detected": "つながったパックは見つかりません",
"Unit %d  -  EXP BATTERY CAPACITY": "%d号機  -  拡張バッテリー容量",
"Unit %d  -  RATED CAPACITY": "%d号機  -  定格容量",
"rounds to %d Wh": "%d Wh に丸めます",
"0 = no expansion battery": "0 ＝ 拡張バッテリーなし",
"model default: %d Wh": "機種の値：%d Wh",
"DONE": "完了", "no clock": "時計なし",
}
# shown in the big title font (montserrat_48)
BIG = ["CHARGER 1  TYPE", "ALL UNITS", "LIGHT", "SET CLOCK", "WI-FI", "WEB", "FIRMWARE UPDATE", "C6 RADIO",
       "FIRMWARE VERSIONS", "SETTINGS", "OUTSIDE TEMP", "SET", "AUTO DIM  (NIGHT)", "STATS", "BLUETOOTH PASSWORD",
       "CORES3 SUB UNIT", "DEVICE", "UNIT PASSWORD", "DONE"]
JA.update({
"SCREEN & SOUND": "画面と音", "CONNECTIONS": "接続", "CLOCK & STORAGE": "時計と保存", "POWER & UPDATE": "電源と更新",
"%d min  -  tap to change": "%d 分  -  タップで変更", "never  -  tap to change": "しない  -  タップで変更",
"SCREEN SLEEP": "画面オフ", "on  %d:00 - %d:00": "オン  %d時〜%d時", "off": "オフ",
"LANGUAGE / 言語": "言語 / Language",
"now %.1f C": "現在 %.1f℃", "CLOCK": "時計",
"settings and units -> SD card": "設定と号機を SD カードに保存",
"hold: back from the SD card, then restart": "長押し：SD カードから戻して再起動",
"TAB5 CHARGING": "Tab5 の充電", "on  -  hold to turn off": "オン  -  長押しでオフ", "off  -  hold to turn on": "オフ  -  長押しでオン",
"new version available": "新しい版があります", "now %s": "今の版 %s",
})
JA.update({"LEFT %s": "残り %s", "~LEFT %s": "残り 約%s", "FULL %s": "満充電まで %s", "~FULL %s": "満充電まで 約%s"})
JA.update({
"DIAGNOSTICS": "診断とログ", "Unit %d  %.20s": "%d号機  %.20s",
"connected  -  tap: next unit": "接続中  -  タップで次の号機", "not connected  -  tap: next unit": "未接続  -  タップで次の号機",
"No unit registered": "号機が登録されていません", "the logs are written to the SD card": "ログは SD カードに書きます",
"REGISTER SURVEY  (read only)": "レジスタ調査（読むだけ）",
"running %d%%  -  tap to stop": "実行中 %d%%  -  タップで停止", "done  -  SD REGDUMPn.TXT": "完了  -  SD の REGDUMPn.TXT",
"stopped": "停止しました", "short survey  -> SD REGDUMPn.TXT": "短い調査  → SD の REGDUMPn.TXT",
"REG DUMP": "レジスタ調査", "WIDE SURVEY": "全体調査",
"full survey (takes longer)  -> SD REGDUMPn.TXT": "全部を調べる（時間がかかります）→ SD の REGDUMPn.TXT",
"FRAME LOG": "フレームログ", "recording %d  -  tap to stop": "記録中 %d  -  タップで停止",
"done %d  -  SD FLOGn.TXT": "完了 %d  -  SD の FLOGn.TXT", "start, then RELINK  -> SD FLOGn.TXT": "開始して再接続  → SD の FLOGn.TXT",
"reconnect the unit (to catch its report)": "号機をつなぎ直す（報告を記録するため）",
"register survey, frame log  (for development)": "レジスタ調査・フレームログ（開発用）",
})
JA.update({m: "%d月" % (i + 1) for i, m in enumerate(["Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"])})
JA.update({
"done": "完了", "short survey": "短い調査（読むだけ）", "full survey (takes longer)": "全部を調べる（時間がかかります）",
"done %d": "完了 %d", "start, then RELINK": "開始してから再接続",
"DOWNLOAD IN A BROWSER": "ブラウザで取り出す", "SD CARD FILES": "SD のファイル一覧",
"open on a phone / PC on the same Wi-Fi": "同じ Wi-Fi のスマホ・PC のブラウザで開く",
"Wi-Fi off": "Wi-Fi 未接続", "OR": "または", "if the address above does not open": "上のアドレスで開かないとき",
})
JA.update({"EXP BATTERY (AUTO = detected)": "拡張バッテリー（自動＝検出した値）", "EXP BATTERY": "拡張バッテリー"})
JA.update({"running  -  %d / %d units": "動作中  -  %d / %d 台", "not connected  -  write its program here": "未接続  -  ここでプログラムを書き込み"})
JA.update({"MANUAL": "手動設定中"})
JA.update({'-> say "Hey Siri, dengen"': '→「Hey Siri、電源」と話しかける'})
JA.update({
'SAY AFTER "Hey Siri, dengen":': '「Hey Siri、電源」のあとに話す言葉：',
"Unit 1 ... Unit 13  (switch)": "「1号機」〜「13号機」（表示を切替）",
"next unit": "「次の号機」",
"level  (read out)": "「残量」（読み上げ）",
"AC on / AC off": "「AC オン」「AC オフ」",
"DC on / DC off": "「DC オン」「DC オフ」（DC オフは確認なし）",
"brightness 0-10  (ext. light, 0 = off)": "「明るさ0」〜「明るさ10」（外部ライト）",
"light on / light off": "「点灯」「消灯」（外部ライト）",
})
JA.update({"3 GRAPHS": "3つのグラフ"})
JA.update({
".. (up)": ".. （上のフォルダ）", "folder": "フォルダ", "START": "先頭", "END": "末尾",
"DELETE\n(hold)": "削除\n（長押し）", "Deleted: %.40s": "削除しました：%.40s", "Could not delete: %.40s": "削除できません：%.40s",
"(no memory)": "（メモリ不足）", "(not a text file)": "（テキストのファイルではありません）",
})
JA.update({"DELETE THIS FOLDER": "このフォルダを削除", "hold: the folder and everything in it": "長押し：フォルダと中身を全部消します",
"Deleted folder %.30s (%d files)": "フォルダ %.30s を削除しました（%d 個）"})
JA.update({
"A: in %d / out %d W": "A：入力 %d / 出力 %d W", "B: in %d / out %d W": "B：入力 %d / 出力 %d W",
"B: port = %d W": "B：ポート = %d W",
"A: car DC1 %d W, stn DC3 %d W": "A：車 DC1 %d W、号機 DC3 %d W", "B: car DC3 %d W, stn DC2 %d W": "B：車 DC3 %d W、号機 DC2 %d W",
})
JA.update({
"SEND TO A PHONE": "スマホに送る", "ALL LOGS AS A ZIP": "ログをまとめて ZIP で",
"show a QR: the phone saves one ZIP, then send it by LINE": "QR を出します。スマホで ZIP を保存して LINE で送れます",
"1. Phone on the same Wi-Fi as the Tab5": "1. スマホを Tab5 と同じ Wi-Fi に",
"2. Scan this QR with the camera": "2. カメラでこの QR を読む",
"3. Download the ZIP": "3. ZIP をダウンロード",
"4. Send it by LINE (share the file)": "4. LINE でファイルを送る",
"Inside: restart / operation history, connection log, OBD log,": "中身：起動・操作の履歴、接続ログ、OBD ログ、",
"register surveys, frame logs, the last 3 days. No passwords.": "レジスタ調査、フレームログ、直近3日分の記録。パスワードは入りません。",
})
JA.update({
"NICKNAME": "ニックネーム",
"The name your logs are sent under, so the developer knows whose they are.": "ログを送るときの名前です。開発者が誰のログか分かるように使います。",
"Letters and numbers, 2 to 20. It can be changed later in SETTINGS.": "英数字で 2〜20 文字。あとで設定から変えられます。",
"At least 2 characters, please": "2 文字以上で入れてください",
"(nickname)": "（ニックネーム）",
"not set  -  needed to send logs": "未設定  -  ログを送るのに必要です",
"SEND TO THE DEVELOPER (DISCORD)": "開発者に送る（Discord）",
"SEND LOGS NOW": "今すぐログを送る", "not in this firmware": "この版には入っていません",
"set a nickname first": "先にニックネームを設定してください",
"as %s  -  all logs as one ZIP": "%s として  -  ログをまとめて ZIP で",
"AUTO SEND AFTER A CRASH": "異常な再起動のあと自動で送る",
"on  -  tap to turn off": "オン  -  タップでオフ", "off  -  tap to turn on": "オフ  -  タップでオン",
"restarted while sending - auto send skipped": "前回は送信中に再起動しました。自動送信は止めています（次は圧縮なしで送ります）", "SCREEN COLOURS": "画面の色", "STANDARD (3)": "標準版（3台）", "5 UNITS": "5台版", "Write the 5-unit C6 firmware (faster Wi-Fi)? Units 6-8 on the Tab5 stop connecting.": "5台版の C6 ファームを書き込みますか？（Wi-Fi が速い）Tab5 直結の 6〜8 台目はつながらなくなります。", "The C6 chip carries Wi-Fi and Bluetooth. Standard: 3 units, latest (2.13.50): 5 units.": "C6 チップは Wi-Fi と Bluetooth を受け持ちます。標準版は3台、最新版（2.13.50）は5台まで。", "more units need the CoreS3 sub unit": "これ以上は CoreS3 子機が必要です", "Write the standard C6 firmware (3 units)? Units 4-8 on the Tab5 stop connecting.": "標準版（3台）の C6 ファームを書き込みますか？ Tab5 直結の 4〜8 台目はつながらなくなります。", "WI-FI CHOICE": "Wi-Fi の切り替え", "home only": "自宅固定", "phone only": "スマホ固定", "home first": "自宅優先", "phone first": "スマホ優先", "PHONE": "スマホ", "HOME": "自宅", "LIGHT SWITCH": "明るさの切り替え", "COLOUR: DARK LOOK AT": "色：この値以下で暗い背景", "LEVEL: DARK LEVEL AT": "明るさ：この値以下で暗く", "Each switches back at +10. Full brightness at the level value + 40.": "どちらも +10 で元に戻ります。明るさは値 +40 でいちばん明るくなります。", "0 = off.  Cover the camera to see the dark reading.": "0 ＝ 切り替えない。カメラを指で隠すと暗いときの値が分かります。", "colour %d / level %d  -  now %d": "色 %d ／ 明るさ %d  -  いま %d", "SCREEN LEVEL WHEN DARK": "暗いときの画面の明るさ", "At the dark reading or below: dark look and this level.": "区切り以下（暗い）：暗い背景とこの明るさ", "0 = never dark.  Cover the camera to see the dark reading.": "0 ＝ 暗い背景にしない。カメラを指で隠すと暗いときの値が分かります", "camera stopped this boot (froze)": "今回はカメラを止めています（固まったため）", "camera not available": "カメラが使えません", "off  -  now %d": "切り替えない  -  いま %d", "dark at %d or less  -  now %d": "%d 以下で暗く  -  いま %d", "now: -": "いま：-", "now: %d  (dark)": "いま：%d（暗い）", "now: %d  (light)": "いま：%d（明るい）", "SWITCH TO DARK AT": "この明るさ以下で暗くする", "off": "オフ", "At this reading or below: dark look, night level.": "この値以下：暗い背景・夜間減光の明るさ", "Brighter again from +10, full brightness from +40.": "+10 で元に戻り、+40 以上でいちばん明るく", "0 = never dark (the level still follows the light).": "0 ＝ 暗い背景にしない（明るさは周りに合わせて変わります）", "Cover the camera to see the dark reading.": "カメラを指で隠すと、暗いときの値が分かります", "off  -  turned off after a freeze": "オフ  -  固まったため自動でオフにしました", "LIGHT SENSOR (CAMERA)": "明るさセンサー（カメラ）", "off  -  tap to turn on": "オフ  -  タップでオン", "on  -  camera not available": "オン  -  カメラが使えません", "on  -  measuring...": "オン  -  測っています...", "on  -  light %d / 255  -  tap to turn off": "オン  -  明るさ %d / 255  -  タップでオフ", "standard  -  tap: bright text": "標準  -  タップでくっきり文字に", "bright text  -  tap: light": "くっきり文字  -  タップで白背景に", "light  -  tap: standard": "白背景  -  タップで標準に", "sending...": "送信中...", "waiting for Wi-Fi": "Wi-Fi を待っています", "no Wi-Fi": "Wi-Fi がありません",
"sent (%u KB)": "送りました（%u KB）", "no nickname": "ニックネームがありません", "no memory": "メモリ不足",
"logs too large": "ログが大きすぎます", "Discord answered %d": "Discord の返事 %d",
"sending broke off": "送信が途中で切れました", "no connection to Discord": "Discord につながりません",
})
JA.update({"TO RELEASE": "リリース版へ", "TO BETA": "ベータ版へ", "BETA CHANNEL": "ベータチャンネル",
"Test builds, for testers. Enter the beta word.": "テスター向けの検証版です。合言葉を入れてください。",
"Not the beta word": "合言葉が違います"})
JA.update({"PC APP (WINDOWS)": "PC アプリ（Windows）",
"downloading... %d%%": "ダウンロード中... %d%%",
"saved: PC/DPCOLL.EXE  -  tap to download again": "保存しました：PC フォルダの DPCOLL.EXE  -  タップでもう一度",
"failed: %s": "失敗：%s",
"tap: download the Windows app to the card (PC/DPCOLL.EXE)": "タップ：Windows アプリを SD に保存（PC フォルダの DPCOLL.EXE）",
"no connection": "つながりません", "not enough memory": "メモリが足りません",
"cannot write to the SD card": "SD カードに書けません", "download incomplete, try again": "ダウンロードが途中で切れました。もう一度試してください",
"low memory - restart the Tab5": "メモリ不足です。Tab5 を再起動してください"})
JA.update({"kept on the card automatically (PC/DPCOLL.EXE)  -  tap: now": "自動で SD に保存します（PC フォルダの DPCOLL.EXE）  -  タップで今すぐ"})

JA.update({"SYSTEM": "システム"})

JA.update({
"Unit %d  Charger 2  settings": "%d号機  Charger 2  充電の設定",
"CHARGING VOLTAGE": "充電電圧", "CHARGING POWER (max W)": "最大 W（蓄電システム入力パワー）",
"now %.1f V  (%.1f - %.1f V)": "今 %.1f V（%.1f〜%.1f V）", "now %d W  (0 - %d W)": "今 %d W（0〜%d W）",
"SEND": "送る", "WAIT %d s": "あと %d 秒",
"voltage sent; power %d W follows after 10 s": "電圧を送りました。最大 %d W は10秒後に送ります",
"only the changed item is sent; 10 s between changes (BLUETTI app rule)": "変えた項目だけ送ります。次の変更まで10秒あけます（BLUETTIアプリと同じ）",
"sent - reading back": "送りました（読み返し中）", "not connected": "つながっていません",
"wait 10 s": "10秒待ってください", "nothing changed": "変更がありません",
})

JA.update({"BATTERY %d%%": "BLUETTI電池 %d%%", "NO BATTERY": "電池なし", "PPS (CHG)": "PPS（CHGポート）"})

JA.update({"now %d W  (%d - %d W)": "今 %d W（%d〜%d W）"})

JA.update({"set - read back OK": "設定しました（読み返しOK）"})

JA.update({
"Unit %d  Charger 2  reverse charging": "%d号機  Charger 2  逆充電",
"station -> car battery. Stops by itself when the car battery reaches 12.6 V.": "号機 → 車のバッテリー。車のバッテリーが 12.6V になると自動で止まります。",
"MODE": "モード", "TRICKLE": "トリクル", "PULSE": "パルス", "TOP-UP": "充電補填",
"TOP-UP POWER": "充電補填の電力",
"ON / OFF and MODE are sent at the tap; 10 s between changes": "オン/オフとモードはタップですぐ送ります。次の変更まで10秒あけます",
"SEND TOP-UP POWER": "電力を送る", "tap to change": "タップで変更",
"ON": "オン", "OFF": "オフ",
})

JA.update({
"TOUCH SENSITIVITY": "タッチの感度",
"normal  -  tap: lower": "標準  -  タップで低め",
"lower  -  tap: lowest": "低め  -  タップでもっと低く",
"lowest  -  tap: normal": "もっと低く  -  タップで標準",
})

JA.update({
"CORES3 STANDALONE": "CoreS3 単体版",
"Program: standalone CoreS3 (%s)": "プログラム：CoreS3 単体版（%s）",
"SWITCH TO SUB UNIT": "サブユニットにする", "SWITCH TO STANDALONE": "単体版にする",
"Done. Press the CoreS3 reset button once if it does not start.": "完了。起動しないときは CoreS3 のリセットボタンを 1 回押してください。",
"Ready to write %s.": "%s を書き込めます。",
"Erases everything on the CoreS3. Write the standalone program?": "CoreS3 の中身をすべて消して、単体版を書き込みますか？",
"WRITE": "書き込む",
})
BIG.append("CORES3 STANDALONE")

JA.update({
"CORES3 PAIRING": "CoreS3 の登録",
"Connecting over Bluetooth...": "Bluetooth でつないでいます…",
"Press OK on the CoreS3 screen.": "CoreS3 の画面で OK を押してください。",
"Registered. The CoreS3 joins this Tab5's Wi-Fi.": "登録しました。CoreS3 はこの Tab5 と同じ Wi-Fi につながります。",
"Refused on the CoreS3.": "CoreS3 で断られました。",
"Could not reach the CoreS3. Press TAB5 on its Wi-Fi page and try again.": "CoreS3 につながりません。CoreS3 の Wi-Fi 画面で TAB5 を押してから、もう一度。",
"This Tab5 has no Wi-Fi saved. Set up Wi-Fi first.": "この Tab5 に Wi-Fi が設定されていません。先に Wi-Fi を設定してください。",
"The Tab5 hands over its Wi-Fi settings (both networks). The CoreS3 keeps working on its own.": "Tab5 の Wi-Fi 設定（2つとも）を CoreS3 に渡します。CoreS3 はこれまでどおり単体でも動きます。",
"CORES3 UNITS >": "CoreS3 の号機 >",
"CORES3 UNITS": "CoreS3 の号機",
"CORES3 >": "CoreS3 >",
"standalone CoreS3s on this Wi-Fi": "同じ Wi-Fi にいる CoreS3 単体版",
"sending...": "送っています…",
"sent": "送りました",
"no answer from the CoreS3": "CoreS3 から返事がありません",
"No CoreS3 registered. On the CoreS3: Wi-Fi > TAB5, then tap it in DEVICE > NEARBY.": "登録した CoreS3 はありません。CoreS3 の Wi-Fi 画面で TAB5 を押し、Tab5 の「機器」の近くの号機でタップします。",
"Tab5 Wi-Fi is off": "Tab5 の Wi-Fi がつながっていません",
"other network / not seen": "別のネットワーク / 見えません",
"looking...": "さがしています…",
"TAP AGAIN": "もう一度タップ",
"no units registered on this CoreS3": "この CoreS3 に号機の登録はありません",
"IN %d W": "入力 %d W", "OUT %d W": "出力 %d W",
"AC ON": "AC オン", "AC OFF": "AC オフ", "DC ON": "DC オン", "DC OFF": "DC オフ",
"DEVICE >": "機器 >",
"registered - tap to send Wi-Fi again": "登録済 - タップで Wi-Fi をもう一度送る",
"standalone CoreS3": "CoreS3 単体版",
})
BIG.append("CORES3 PAIRING"); BIG.append("CORES3 UNITS")

JA.update({
"Registered as child %d (bluetti%d.local).": "子機 %d として登録しました（bluetti%d.local）。",
"4 CoreS3s are registered. Forget one first (CORES3 >).": "CoreS3 は 4 台まで登録できます。先に 1 台削除してください（CoreS3 >）。",
"The Tab5 links to it over Bluetooth. The CoreS3 keeps its own Wi-Fi and works on its own too.": "Tab5 とは Bluetooth でつながります。CoreS3 の Wi-Fi は CoreS3 の設定のままで、単体でも動きます。",
"CoreS3 %d  (bluetti%d)": "子機 %d  （bluetti%d）",
"pair it again (DEVICE > NEARBY)": "登録し直してください（機器 > 近くの号機）",
"not in reach": "届きません",
"registered - tap to register again": "登録済 - タップで登録し直す",
"standalone CoreS3s, over Bluetooth (or the same Wi-Fi)": "CoreS3 単体版（Bluetooth、または同じ Wi-Fi）",
"refused - pair the CoreS3 again": "断られました - CoreS3 を登録し直してください",
})

JA.update({
"Child %d-%d  %.16s": "子機%d-%d  %.16s",
"Child %d-%d  %.14s": "子機%d-%d  %.14s",
"not connected to the CoreS3": "CoreS3 と号機がつながっていません",
"CoreS3 not in reach": "CoreS3 に届きません",
"via CoreS3 %d (%s)": "子機 %d 経由（%s）",
"TOTAL IN": "入力合計", "TOTAL OUT": "出力合計",
})

JA.update({"Update the CoreS3 to 2026-12-22g or later for all values": "すべての値を出すには CoreS3 を 2026-12-22g 以降に更新してください"})

JA.update({"The Tab5 links to it over Bluetooth and copies its Wi-Fi to it once. The CoreS3 works on its own too.": "Tab5 とは Bluetooth でつながり、Tab5 の Wi-Fi 設定を一度だけ写します。CoreS3 は単体でも動きます。"})

JA.update({"reading from the CoreS3...": "CoreS3 から読んでいます…", "no answer from the CoreS3": "CoreS3 から返事がありません"})

JA.update({"DAY / MONTH: PC app": "日・月は PC アプリで"})

JA.update({
"CHILD %d SETTINGS": "子機%d の設定",
"Needs the Bluetooth link to the child (CORES3 UNITS shows it).": "子機と Bluetooth でつながっているときに使えます（CoreS3 の号機の画面で確認）。",
"DISPLAY": "表示",
"JAPANESE": "日本語", "ENGLISH": "English",
"COLOR: STANDARD": "色：標準", "COLOR: BRIGHT": "色：明るい", "COLOR: LIGHT": "色：ライト",
"TOUCH: NORMAL": "タッチ：標準", "TOUCH: LOWER": "タッチ：低め", "TOUCH: LOWEST": "タッチ：もっと低く",
"BRIGHT: AUTO": "明るさ：自動", "BRIGHT: HIGH": "明るさ：高", "BRIGHT: LOW": "明るさ：低",
"COPY FROM THIS TAB5": "この Tab5 から写す",
"WI-FI": "Wi-Fi", "WEATHER PLACE": "外気温の場所", "LOG NAME / AUTO SEND": "ログの名前・自動送信",
"now: %s%s%s   log: %s%s": "今：%s%s%s   ログ：%s%s",
"UNITS  %d / %d": "号機  %d / %d",
"STANDBY AC %d W": "待機 AC %d W", "DC %d W": "DC %d W",
"DELETE": "削除", "SURE?": "本当に？",
"+ ADD A UNIT": "+ 号機を追加",
"SETTINGS >": "設定 >",
"CHILD %d: ADD A UNIT": "子機%d：号機を追加",
"units the child hears (tap to register on it)": "子機が見つけた号機（タップで子機に登録）",
"The child is full. Delete a unit first.": "子機はいっぱいです。先に1台削除してください。",
"needs the Bluetooth link": "Bluetooth でつながっていません",
" (auto)": "（自動）",
})
BIG.append("CHILD %d SETTINGS"); BIG.append("CHILD %d: ADD A UNIT")

JA.update({"downloading in the background: %d%%": "裏でダウンロード中：%d%%", "downloaded - UPDATE takes a few seconds": "ダウンロード済み - 更新は数秒で終わります"})
JA.update({"sent at %02d:%02d (%u KB)": "%02d:%02d に送りました（%u KB）"})
JA.update({"VOL %d": "音量 %d", "MUTE": "消音"})
JA.update({"Set - read on the home Wi-Fi only": "設定済 - 家の Wi-Fi のときだけ取得します",
           "Home Wi-Fi: %.32s - tap: any Wi-Fi": "家の Wi-Fi：%.32s - タップでどの Wi-Fi でも",
           "Any Wi-Fi - tap: only this Wi-Fi": "どの Wi-Fi でも取得 - タップで今の Wi-Fi だけに"})
JA.update({"USB cable": "USB ケーブル"})
JA.update({"POWER SAVE": "省電力",
           "on  -  full speed while in use  -  tap: off": "オン - 使っている間はフルパワー - タップでオフ",
           "off  -  always full speed  -  tap: on": "オフ - いつもフルパワー - タップでオン"})
JA.update({
 "POWER TEST  (switch parts off, read the current)": "電流の測定（部品を1つずつ止めて電流を見る）",
 "LOG CURRENT EVERY MINUTE": "電流を1分ごとに記録",
 "on  -  to EVENTS, also with the screen off  -  tap: off": "オン - EVENTS に記録（画面が消えていても） - タップでオフ",
 "off  -  tap: on": "オフ - タップでオン",
 "CAMERA (LIGHT SENSOR)": "カメラ（明るさセンサー）",
 "on  -  tap: off from the next start": "オン - タップで次の起動からオフ",
 "off now, on from the next start  -  tap: stay off": "今はオフ、次の起動からオン - タップでオフのまま",
 "on now, off from the next start  -  tap: keep on": "今はオン、次の起動からオフ - タップでオンのまま",
 "off  -  tap: on from the next start": "オフ - タップで次の起動からオン",
 "USB-A 5V": "USB-A の 5V",
 "on  -  tap: off until the next start (a CoreS3 there goes off)": "オン - タップで次の起動までオフ（つないだ CoreS3 も止まります）",
 "WI-FI": "Wi-Fi",
 "on  -  tap: off until the next start (Siri, web, update stop)": "オン - タップで次の起動までオフ（Siri・ブラウザ・更新も止まります）",
})
JA.update({"EXT 5V (GROVE / HEADER)": "外部 5V（Grove・拡張端子）",
           "on  -  tap: off until the next start (a Grove light goes off)": "オン - タップで次の起動までオフ（Grove のライトも消えます）"})
JA.update({"LEVEL: NORMAL LEVEL FROM": "明るさ：この値から通常の明るさ",
           "The level follows the room: the dark level at 0, the normal level at the value above and brighter.": "明るさは周りに合わせて少しずつ変わります。0 で暗いときの明るさ、上の値以上で通常の明るさ。",
           "colour %d / normal from %d  -  now %d": "色 %d ／ 通常 %d から  -  いま %d"})
JA.update({"EXTRA DIM WHEN DARK": "暗いときにさらに暗く（画面に黒を重ねる）"})
JA.update({"DEFAULTS  (30 / 60 / 1 / 70)": "初期値に戻す（30／60／1／70）"})
JA.update({"DEFAULTS": "初期値に戻す"})
JA.update({"8 UNITS (TEST)": "8台版（試験）",
           "Write the 8-unit TEST C6 firmware (2.13.84)? If it misbehaves, write 2.13.50 again.": "8台版（試験、2.13.84）の C6 ファームを書き込みますか？ おかしいときは 2.13.50 を書き直してください。"})
JA.update({"DOWNLOAD %d%%": "ダウンロード %d%%", "WRITE %d%%": "書き込み %d%%"})

JA.update({"WIDE": "大きい", "Write the standalone program? Its settings on the CoreS3 stay.": "単体版を書き込みますか？ CoreS3 の設定（号機・Wi-Fi・登録）は残ります。"})
JA.update({"SCREEN BRIGHTNESS IN A BRIGHT PLACE": "明るい場所での画面の明るさ"})
JA.update({"No free Bluetooth link: units take them all. The CoreS3 needs one. Forget a unit in DEVICE (or switch one off), then try again.": "Tab5 の接続の枠がいっぱいです。CoreS3 用に1つ空けてください。「機器」で号機を1台削除してから、もう一度お試しください。"})

JA.update({"UPDATE THE CORES3 (WI-FI)": "CoreS3 を更新（Wi-Fi）", "SURE? ITS UNITS PAUSE 3 MIN": "もう一度で開始（号機は約3分停止）", "now %s": "今の版 %s"})

JA.update({
 "IPHONE HOTSPOT": "iPhone テザリング",
 "off  -  switches the hotspot on by itself (trial)": "オフ - テザリングを自動で入れる（試験）",
 "on  -  ready": "オン - 準備OK",
 "on from the next start": "次の起動からオン",
 "on  -  no iPhone paired yet": "オン - iPhone が未登録",
 "Off": "オフ",
 "On from the next start - press RESTART": "次の起動から有効です。「再起動」を押してください",
 "No iPhone paired yet - press PAIR": "iPhone が未登録です。「ペアリング」を押してください",
 "Pairing: %d s left - tap Display Plus on the iPhone": "ペアリング中（あと %d 秒）- iPhone で Display Plus をタップ",
 "Paired. Join the iPhone's hotspot once (WI-FI) so the Tab5 knows it": "登録済み。Wi-Fi 画面で一度テザリングにつないでください（Tab5 が覚えます）",
 "Ready - on Wi-Fi now, the iPhone is left alone": "準備OK - いまは Wi-Fi につながっているので、iPhone は呼びません",
 "No Wi-Fi - looking for the saved networks": "Wi-Fi なし - 保存したネットワークを探しています",
 "No Wi-Fi - calling the iPhone": "Wi-Fi なし - iPhone を呼んでいます",
 "No Wi-Fi - no Bluetooth link free to call the iPhone": "Wi-Fi なし - iPhone を呼ぶ Bluetooth の枠が空いていません",
 "The iPhone answered - waiting for its hotspot": "iPhone が応答 - テザリングを待っています",
 "RESTART": "再起動",
 "FORGET (HOLD)": "登録を消す（長押し）",
 "2. Join the iPhone's hotspot once on the WI-FI screen. The Tab5 remembers which network it is.": "2. Wi-Fi 画面で、iPhone のテザリングに一度つなぐ。どれがテザリングかを Tab5 が覚えます。",
 "It takes one Bluetooth link for a few seconds. Trial: it may not work with every iOS version.": "Bluetooth の枠を数秒だけ1本使います。試験機能です。iOS の版によっては動かないことがあります。",
 "The iPhone answered %d times since the start": "起動してから iPhone が %d 回応答",
})

JA.update({
 "The iPhone has not joined yet - press SHOW QR": "iPhone が未登録です。「QR を表示」を押してください",
 "Read the QR with the iPhone's camera - %d s left": "iPhone のカメラで QR を読んでください（あと %d 秒）",
 "No Wi-Fi - the signal network is up, waiting for the iPhone": "Wi-Fi なし - 合図の Wi-Fi を出して iPhone を待っています",
 "The signal network did not start": "合図の Wi-Fi を出せませんでした",
 "CALL BY: WI-FI SIGNAL": "呼び方：Wi-Fi の合図",
 "CALL BY: BLUETOOTH": "呼び方：Bluetooth",
 "SHOW QR": "QR を表示",
 "NEW QR (HOLD)": "QR を作り直す（長押し）",
 "PAIR IPHONE": "ペアリング",
 "LOOKS LIKE: %s": "見せ方：%s",
 "input device": "入力機器", "tablet": "タブレット", "computer": "パソコン", "phone": "電話", "watch": "時計",
 "media player": "メディアプレーヤー", "headphones": "ヘッドホン", "speaker": "スピーカー",
 "3. iPhone: Shortcuts > Automation > Wi-Fi > %s > Run Immediately > Set Personal Hotspot: On.": "3. iPhone の ショートカット > オートメーション > Wi-Fi >「%s」> すぐに実行 >「インターネット共有を設定：オン」。",
 "1. PAIR IPHONE here, then on the iPhone: Settings > Bluetooth > Display Plus.": "1. ここで「ペアリング」を押し、iPhone の 設定 > Bluetooth で Display Plus をタップ。",
 "3. iPhone: Shortcuts > Automation > Bluetooth > Any Device > Run Immediately. If the Wi-Fi name is the home one: nothing. Otherwise: Set Personal Hotspot: On.": "3. iPhone の ショートカット > オートメーション > Bluetooth > 任意のデバイス > すぐに実行。Wi-Fi の名前が家のものなら何もしない、それ以外なら「インターネット共有を設定：オン」。",
 "LOOKS LIKE: the kind of device the iPhone sees. After a change remove Display Plus on the iPhone and pair again.": "見せ方：iPhone から何の機器に見えるか。変えたら、iPhone で Display Plus の登録を解除して、ペアリングし直してください。",
 "1. SHOW QR here and read it with the iPhone's camera: the iPhone joins the Tab5's small network once.": "1. ここで「QR を表示」を押し、iPhone のカメラで読む。iPhone が Tab5 の小さな Wi-Fi に一度つながります。",
 "Away from the other saved Wi-Fi the Tab5 puts this small network up. The iPhone joins it and its hotspot comes on.": "もう一方の保存済み Wi-Fi（家など）が近くにないとき、Tab5 がこの小さな Wi-Fi を出します。iPhone がつながると、テザリングが入ります。",
 "Trial: with its screen off the iPhone may take a while to notice.": "試験機能です。画面を消した iPhone は、気づくまで時間がかかることがあります。",
})

JA.update({"TO HOME": "家の Wi-Fi へ",
 "On the iPhone's hotspot - goes back when the home Wi-Fi is in range": "iPhone のテザリング中 - 家の Wi-Fi が届けば自動で戻ります"})

JA.update({
 "Plug the dongle into USB-A": "ドングルを USB-A に挿してください",
 "The USB port did not start": "USB が起動していません",
 "Something is plugged in, but it is not a Bluetooth dongle": "何か挿さっていますが、Bluetooth ドングルではありません",
 "Dongle found - asking it...": "ドングルを発見 - 確認しています…",
 "The dongle does not answer properly": "ドングルが正しく応答しません",
})

JA.update({
 "Does the iPhone show the same number?": "iPhone にも同じ数字が出ていますか？",
 "The iPhone has forgotten Display Plus: pair again": "iPhone 側の登録が消えています。ペアリングし直してください",
 "The dongle works - pair the iPhone": "ドングルは動いています - iPhone をペアリングしてください",
 "Linked to the iPhone's hotspot for %d s": "iPhone のテザリングに Bluetooth で接続中（%d 秒）",
 "Calling the iPhone...": "iPhone を呼んでいます…",
 "Paired. On the home Wi-Fi the iPhone is left alone": "登録済み。家の Wi-Fi では iPhone を呼びません",
 "Paired - trying again in a moment": "登録済み - まもなくもう一度呼びます",
 "Paired": "登録済み", "YES": "はい", "NO": "いいえ",
 "LINK BY ITSELF: ON": "自動でつなぐ：オン", "LINK BY ITSELF: OFF": "自動でつなぐ：オフ", "LINK NOW": "今つなぐ",
 "The iPhone did not answer (out of reach, or its Bluetooth is off)": "iPhone が応答しません（遠い、または Bluetooth がオフ）",
 "No answer in time": "時間内に応答がありません",
 "Last time it ended with code %d": "前回は番号 %d で終わりました",
 "2. On the iPhone leave Personal Hotspot > Allow Others to Join on.": "2. iPhone の インターネット共有 >「ほかの人の接続を許可」はオンのままにする。",
 "3. LINK NOW links for 15 minutes even at home (to try it). LINK BY ITSELF: always when the home Wi-Fi is not there.": "3. 「今つなぐ」は家でも15分間つなぎます（試験用）。「自動でつなぐ」は、家の Wi-Fi がないときにいつもつなぎます。",
})

JA.update({"%s  -  home: %s  phone: %s": "%s  -  自宅: %s  スマホ: %s"})
JA.update({"hotspot mode": "テザリング専用"})
JA.update({
 "Tap your iPhone": "自分の iPhone をタップしてください",
 "Open Settings > Bluetooth on the iPhone. Listening...": "iPhone の 設定 > Bluetooth を開いてください。さがしています…",
 "(asking for its name)": "（名前を確認中）",
 "1. PAIR IPHONE, open Settings > Bluetooth on the iPhone, then tap the iPhone in the list here (not Display Plus on the iPhone). Compare the number and press YES on both.": "1. 「ペアリング」を押し、iPhone の 設定 > Bluetooth を開く。この画面に出た iPhone をタップ（iPhone 側の Display Plus は押さない）。数字を見比べて、両方で「はい」。",
})
JA.update({
 "The iPhone closed or refused the hotspot link (%s). Is Allow Others to Join on?": "iPhone がテザリングの回線を閉じたか、断りました（%s）。「ほかの人の接続を許可」はオンですか？",
 "Address from the iPhone: %d.%d.%d.%d  -  answers: %d": "iPhone からもらった住所: %d.%d.%d.%d  -  返事: %d 回",
 "Asking the iPhone for an address...": "iPhone に住所（IP）を頼んでいます…",
 "The last link lasted %d s": "前回の接続は %d 秒つながっていました",
})
JA.update({"Trial: with no Wi-Fi the Tab5 uses this link for the weather, logs, Siri and updates (slower).": "試験：Wi-Fi がないとき、天気・ログ送信・Siri・更新をこの接続で行います（遅め）。"})
JA.update({"linked over Bluetooth": "Bluetooth で接続中",
 "on  -  links by itself when there is no Wi-Fi": "オン - Wi-Fi がないとき自動でつなぎます",
 "off  -  needs a USB Bluetooth dongle (trial)": "オフ - USB の Bluetooth ドングルが必要（試験）"})
JA.update({
 "BLUETTI OVER USB": "USB で BLUETTI 接続",
 "on  -  %d units": "オン - %d 台",
 "This dongle cannot do BLE": "このドングルは BLE に対応していません",
 "This dongle can do BLE": "このドングルは BLE に対応しています",
 "The dongle does not listen": "ドングルが検索を始められません",
 "Listening...": "さがしています…",
 "Works  -  %d units linked over the dongle": "動いています - ドングル経由で %d 台接続中",
 "USE IT: ON": "使う：オン", "USE IT: OFF": "使う：オフ", "UNITS >": "機器一覧 >",
 "This dongle holds %d links at most": "このドングルでつなげるのは %d 台までです",
 "HEARD BY THE DONGLE": "ドングルで見つかった機器",
 "To move a unit to the dongle: UNITS > SETTINGS of the unit > LINK: USB. New units go there by themselves when the Tab5's own links are full.": "機器をドングルに移すには：機器一覧 > その機器の設定 >「接続：USB」。Tab5 本体の枠がいっぱいのときは、新しい機器が自動でドングルに入ります。",
 "LINK: USB": "接続：USB", "now via the USB dongle": "今は USB ドングル経由",
})
JA.update({"ADD: USB": "追加：USB", "AUTO: USB FIRST": "自動：USB 優先"})
JA.update({
 "The CoreS3 is not waiting. Press TAB5 on its Wi-Fi page first (WAITING), then try again.": "CoreS3 が待ち受けていません。先に CoreS3 の Wi-Fi 画面で TAB5 を押し、WAITING になってからもう一度どうぞ。",
 "This dongle hears no device at all. Try another one (ELECOM LBT-UAN06C2 works).": "このドングルは電波を1つも拾えていません。別のドングルを使ってください（エレコム LBT-UAN06C2 は動作確認済み）。",
})
JA.update({"multihoming": "マルチホーミング（Wi-Fi＋BT）"})
JA.update({"iPhone over Bluetooth:  http://%s/": "iPhone から BT 経由：http://%s/"})
JA.update({
 "SHARE THE NET": "ネットの中継", "on  -  %d devices": "オン - %d 台接続中",
 "off  -  the Tab5's net for other devices": "オフ - Tab5 のネットをほかの機器でも使う",
 "Other devices join the Tab5's own Wi-Fi and use its net: home Wi-Fi, the phone or Bluetooth, whichever works.": "ほかの機器を Tab5 の Wi-Fi につなぐと、自宅 Wi-Fi・スマホ・Bluetooth のうち使える回線でネットに出られます。",
 "SHARING: ON": "中継：オン", "SHARING: OFF": "中継：オフ", "Wi-Fi name": "Wi-Fi の名前", "Password": "パスワード",
 "%d of 4 devices joined": "接続中：%d 台（4台まで）", "goes out over: home Wi-Fi": "使っている回線：自宅 Wi-Fi",
 "goes out over: the phone's Wi-Fi": "使っている回線：スマホの Wi-Fi", "goes out over: the phone, Bluetooth": "使っている回線：スマホ（Bluetooth）",
 "no net at the moment": "今はネットにつながっていません", "Join by camera": "カメラで読み取って接続", "Did not start: %s": "始められません：%s", "Starting...": "準備しています…",
 "Bluetooth carries about 0.5 Mbps: enough for small devices, not for video. Joined devices can open the Tab5's page.": "Bluetooth は約 0.5 Mbps です。小さな機器には十分ですが、動画には向きません。つないだ機器からは Tab5 の画面も開けます。",
})
JA.update({"Faster after a restart of the Tab5": "Tab5 を再起動すると、もっと速くなります"})
JA.update({
"NETWORK": "ネットワーク", "POWER & SUPPORT": "電源・サポート",
"Wi-Fi, iPhone hotspot, sharing the net, Siri": "Wi-Fi、iPhone テザリング、ネットの中継、Siri",
"brightness, volume, colours, when it goes dark": "明るさ、音量、画面の色、消えるまでの時間",
"password, link over USB, CoreS3 sub unit": "号機のパスワード、USB での接続、CoreS3 子機",
"clock, outside temperature, SD card, backup": "時計、外気温、SD カード、バックアップ",
"charging the Tab5, power save, nickname, logs": "Tab5 の充電、省電力、ニックネーム、ログ",
"Connect to the internet": "インターネットにつなぐ", "Use from other devices": "ほかの機器から使う",
"choose a Wi-Fi network and enter its password": "つなぐ Wi-Fi を選んで、パスワードを入れる",
"home or phone: which one to use": "自宅とスマホ、どちらの Wi-Fi を使うか",
"the iPhone's net over Bluetooth  (needs a USB dongle)": "iPhone の回線を Bluetooth で使う（USB ドングルが必要）",
"other devices use the internet through the Tab5": "ほかの機器が Tab5 を通してネットを使う",
"operate it by voice or from the phone's browser": "声や、スマホのブラウザで操作する",
"linked": "接続中", "in use": "使用中",
"home: %s   phone: %s": "自宅: %s   スマホ: %s",
"always the home Wi-Fi": "いつも自宅の Wi-Fi を使う", "always the phone's hotspot": "いつもスマホのテザリングを使う",
"home Wi-Fi when it is there, else the phone": "自宅の Wi-Fi を優先。なければスマホ（迷ったらこれ）",
"the phone when it is there, else home Wi-Fi": "スマホを優先。なければ自宅の Wi-Fi",
"looks for the phone's hotspot all the time  (for the car)": "スマホのテザリングを探し続ける（車で使う人向け）",
"Wi-Fi and the iPhone's Bluetooth together  (needs a USB dongle)": "Wi-Fi と iPhone の Bluetooth を同時に使う（USB ドングルが必要）",
})
JA.update({
"HOME WI-FI": "自宅の Wi-Fi", "PHONE WI-FI": "スマホの Wi-Fi",
"WI-FI & HOTSPOT": "Wi-Fi・テザリング", "BT HOTSPOT": "BT テザリング",
"home, phone, BT hotspot, which one to use, sharing": "自宅、スマホ、BT テザリング、切り替え、中継",
"Wi-Fi, BT hotspot, sharing the net, Siri": "Wi-Fi、BT テザリング、ネットの中継、Siri",
"the router at home: choose it and enter its password": "家のルーターを選んで、パスワードを入れる",
"the phone's hotspot: choose it and enter its password": "スマホのテザリングを選んで、パスワードを入れる",
"not set": "未設定", "saved: %s": "保存中: %s", "nothing saved yet": "まだ保存していません",
})
JA.update({
"the iPhone's net over Bluetooth": "iPhone の回線を Bluetooth で使う",
"plug the Bluetooth dongle into USB-A to use this": "USB-A に Bluetooth ドングルを挿すと使えます",
"no dongle": "ドングルなし", "checking...": "確認中...",
})
JA.update({
"With the dongle plugged in, units go over it by themselves. To keep one on the Tab5: UNITS > SETTINGS of the unit > LINK: TAB5.": "ドングルを挿すと、機器は自動でドングル側につながります。Tab5 本体につないだままにする機器は、機器一覧 > その機器の設定 >「接続：Tab5」にしてください。",
"in use, no dongle": "使用中（ドングルなし）",
})
JA.update({
"USE OF THE DONGLE": "USB ドングルの使い道", "for the net, for BLUETTI units, or both": "ネット用、BLUETTI 用、または両方",
"not used": "使わない", "net only": "ネット専用", "BLUETTI only": "BLUETTI 専用", "both": "両方",
"the iPhone's net over Bluetooth. BLUETTI units stay on the Tab5": "iPhone の回線だけに使う。BLUETTI は Tab5 本体につなぐ",
"for many BLUETTI units: up to 8 more links. No BT hotspot": "BLUETTI が多い人向け。最大8台分の枠が増える。BT テザリングなし",
"the iPhone's net and BLUETTI units together": "iPhone の回線と BLUETTI の接続を同時に使う",
})
JA.update({
"SPEED TEST": "速度テスト", "how fast the net is, and where it gets slow": "ネットの速さと、どこで遅くなるかを測る",
"From the internet to the Tab5": "インターネット → Tab5", "measuring, %d s": "測定中、あと %d 秒",
"Nothing came from the internet": "インターネットから届きませんでした",
"All three legs of the shared net": "中継の3区間をまとめて測る",
"Open this address on the device that has joined the Tab5's Wi-Fi. It measures the internet to the Tab5, the Tab5 to the device, and the whole way.": "Tab5 の中継につないだ機器で、このアドレスを開いてください。「インターネット → Tab5」「Tab5 → 機器」「全体」の3つを測ります。",
"One test takes about 10 to 40 MB.": "1回で 10〜40 MB ほど通信します。",
})
JA.update({"MEASURE": "測る", "best second %d.%d Mbps": "最高 %d.%d Mbps"})
JA.update({"BUS: 40 MHz": "バス：40 MHz", "BUS: 20 MHz": "バス：20 MHz", "YES, RESTART": "はい、再起動",
"Bus to the C6 back to 20 MHz? The Tab5 restarts.": "C6 とのバスを 20 MHz に戻しますか？ Tab5 が再起動します。",
"Try the bus to the C6 at 40 MHz? The Tab5 restarts, and goes back to 20 by itself if it fails.": "40 MHz で試しますか？ 再起動し、だめなら自動で 20 に戻ります。"})
JA.update({"STICKS3 RELAY": "スティック中継器", "SWITCH TO STICKS3 RELAY": "スティック中継器にする",
"Program: Wi-Fi relay for the M5StickS3": "プログラム：M5StickS3 用の Wi-Fi 中継",
"2/4  Switching the stick to write mode...": "2/4  スティックを書き込みモードにしています...",
"Done. Press the stick's side button once: it starts as a relay.": "完了。スティックの横のボタンを1回押すと、中継器として動きます。",
"Erases the door remote on the stick. Write the relay program?": "スティックのキーレスは消えます。中継のプログラムを書きますか？",
"1. Unplug the USB dongle and connect the StickS3 to the Tab5 USB-A with a data cable.": "1. USB ドングルを抜き、データ用ケーブルでスティックを Tab5 の USB-A につなぎます。",
"2. Hold the stick's side button about 2 s, let go when the green light blinks.": "2. スティックの横のボタンを約2秒押し、緑のランプが点滅したら離します。",
"3. Press WRITE. When it is done, press the side button once.": "3. 「書き込む」を押します。終わったら横のボタンを1回押します。",
"4. Put the dongle back. The stick needs its own USB power.": "4. ドングルを戻します。スティックは別の USB 電源につないで使います。"})
BIG.append("STICKS3 RELAY")
JA.update({"CORES3 RELAY": "CoreS3 中継器", "SWITCH TO CORES3 RELAY": "CoreS3 中継器にする",
"Program: relay with the USB dongle": "プログラム：USB ドングルつき中継",
"The BLUETTI program on this CoreS3 is replaced. Write the relay?": "この CoreS3 の BLUETTI 用プログラムは消えます。中継用を書き込みますか？",
"1. Unplug the Grove cable and the dongle from the CoreS3, wait 10 s.": "1. CoreS3 から Grove ケーブルとドングルを抜き、10 秒待ちます。",
"2. Connect the CoreS3 to the Tab5 USB-A with a data cable, then press WRITE.": "2. データ用ケーブルで CoreS3 を Tab5 の USB-A につなぎ、「書き込む」を押します。",
"3. Then unplug the cable, put the dongle on the CoreS3 and give it power.": "3. 終わったらケーブルを抜き、CoreS3 にドングルを挿して電源を入れます。"})
BIG.append("CORES3 RELAY")
JA.update({"Not found? Hold its reset button about 3 s until the green light comes on, WRITE again.": "見つからないときは、緑のランプが点くまでリセットボタンを約3秒押し、もう一度書き込みます。"})

JA.update({"OFF ON THE HOME WI-FI: ON": "自宅 Wi-Fi では自動で切る：オン", "OFF ON THE HOME WI-FI: OFF": "自宅 Wi-Fi では自動で切る：オフ"})

JA.update({"USB HOTSPOT": "USB テザリング", "the iPhone's net over the cable on USB-A": "USB-A のケーブルで iPhone のネットを使う",
"iPhone over USB:  http://%s/": "iPhone から（USB）：http://%s/",
"goes out over: the phone, USB cable": "出口：スマホ（USB ケーブル）",
"Talking to the iPhone...": "iPhone と話しています…", "Getting ready (the first time up to a minute)...": "準備しています（初回は1分ほど）…",
"Unlock the iPhone": "iPhone のロックを解除してください", "Press Trust on the iPhone, then its passcode": "iPhone で「信頼」を押して、パスコードを入れてください",
"Trusted": "信頼 OK", "Switch Personal Hotspot on (Allow Others to Join)": "iPhone の「インターネット共有」をオンにしてください",
"Waiting for an address...": "アドレスを待っています…", "Linked: the iPhone's net is there": "つながりました。iPhone のネットが使えます",
"The iPhone said no. Press TRY AGAIN": "iPhone に断られました。「もう一度」を押してください", "The iPhone does not answer. Plug it in again": "iPhone の返事がありません。挿し直してください",
"The iPhone does not let us in. Plug it in again": "iPhone につなげません。挿し直してください", "Could not get ready. Press TRY AGAIN": "準備に失敗しました。「もう一度」を押してください",
"This iPhone behaves differently": "想定と違う iPhone です", "TRY AGAIN": "もう一度",
"1. A-to-C data cable from the Tab5's USB-A to the iPhone. The Bluetooth dongle has to be out.": "1. Tab5 の USB-A と iPhone を、データ用の A-to-C ケーブルでつなぎます。Bluetooth ドングルは抜いておきます。",
"2. On the iPhone: unlock it, Personal Hotspot on, press Trust the first time.": "2. iPhone のロックを解除し、「インターネット共有」をオンにします。初回だけ「信頼」を押します。",
"3. Without the home Wi-Fi the net goes over the cable. SHARE THE NET passes it on to other devices.": "3. 家の Wi-Fi がないときは、ケーブルのネットを使います。「ネットの中継」で、ほかの機器にも分けられます。",
"The iPhone is charged from the Tab5: give the Tab5 power.": "iPhone は Tab5 から充電されます。Tab5 に電源をつないで使ってください。"})
BIG.append("USB HOTSPOT")
JA.update({"An iPhone is on USB-A, not the dongle": "USB-A には iPhone がつながっています（ドングルではありません）"})
JA.update({"FIND A FREE CHANNEL": "空いているチャンネルを探す", "Looking around...": "調べています…", "Channel %d: the one of the joined Wi-Fi": "チャンネル %d（つないでいる Wi-Fi と同じ）",
"Channel %d   (crowded: 1: %d   6: %d   11: %d)": "チャンネル %d（混み具合  1：%d  6：%d  11：%d、小さいほど空き）", "Channel %d": "チャンネル %d"})

JA.update({"USB-A 5V": "USB-A の 5V", "power for the iPhone, the dongle or a CoreS3 there. On again after a restart": "iPhone・ドングル・CoreS3 への電気。再起動するとオンに戻ります",
"OFF (battery low)": "オフ（電池が少ない）", "PLUG IN AGAIN": "つなぎ直す", "USB-A without power for 2 seconds: the same as pulling the cable": "USB-A の電気を 2 秒切ります。ケーブルの挿し直しと同じです",
"USB-A OFF BELOW 20%": "20% を切ったら USB-A オフ", "when the Tab5 runs on its battery. On again as soon as it is charged": "Tab5 が電池で動いているとき。充電を始めるとオンに戻ります",
"IPHONE: USB OR WI-FI": "iPhone は USB と Wi-Fi のどちらを先に", "with the iPhone on the cable: which one first. The other one steps in": "ケーブルでつないでいるとき。だめなら、もう一方に切り替わります",
"Wi-Fi first": "Wi-Fi が先", "USB first": "USB が先", "FIRST: THE PHONE'S WI-FI": "先に使う：iPhone の Wi-Fi", "FIRST: THE USB CABLE": "先に使う：USB ケーブル",
"Switching USB-A on again...": "USB-A を入れ直しています…", "USB-A 5V is switched off": "USB-A の 5V がオフになっています"})

JA.update({"with the iPhone on the cable. Tap to change": "ケーブルでつないでいるとき。押すと変わります",
"Wi-Fi first, USB waits": "Wi-Fi が先、USB 待機", "USB first, Wi-Fi waits": "USB が先、Wi-Fi 待機", "USB only": "USB だけ",
"USE: WI-FI FIRST, USB WAITS": "使い方：Wi-Fi が先、USB は待機", "USE: USB FIRST, WI-FI WAITS": "使い方：USB が先、Wi-Fi は待機", "USE: USB ONLY": "使い方：USB だけ",
"goes out over: USB, the phone's Wi-Fi waits": "出口：USB ケーブル（スマホの Wi-Fi は待機）"})

JA.update({"BT SPEED": "BT の速さ", "tries ways to make the BT hotspot faster, keeps the best": "BT テザリングを速くする方法を試し、一番速いものを使います",
"FIND THE FASTEST WAY": "一番速い方法を探す", "Measuring %d of %d, about 2 minutes in all": "%d / %d を測っています（全部で約2〜3分）",
"About 2 minutes. The net is slow meanwhile": "約2〜3分。その間はネットが遅くなります", "Only while the net goes over Bluetooth": "BT テザリングを使っているときだけ測れます",
"As usual": "今までどおり", "BLUETTI units slower": "BLUETTI の通信を控えめ", "Also no looking for units": "さらに号機を探さない", "Up to 2 Mbps packets": "2 Mbps までの電波",
"Strong 1 Mbps packets": "丈夫な 1 Mbps の電波", "All channels": "全チャンネルを使う", "Other side leads": "主導する側を入れ替え", "In use: %s": "いま使う方法：%s", "link lost": "切れました"})
BIG.append("BT SPEED")

JA.update({"Measuring %d of %d, about 3 minutes in all": "%d / %d を測っています（全部で約3〜4分）", "About 3 minutes. The net is slow meanwhile": "約3〜4分。その間はネットが遅くなります",
"BLUETTI units rest": "BLUETTI の通信を控えめ", "They rest, all channels": "控えめ＋全チャンネル", "Average": "平均", "1st, 2nd, 3rd time": "1回目・2回目・3回目"})

JA.update({"From a device on the Tab5's own Wi-Fi:": "Tab5 の「ネットの中継」につないだ機器から："})

JA.update({"leave the phone's Wi-Fi and join the home one now": "スマホの Wi-Fi をやめて、今すぐ家の Wi-Fi につなぎます"})

JA.update({"NUMBER OF THIS TAB5": "この Tab5 の番号", "with two or more Tab5s in one place: a different number on each": "Tab5 を 2 台以上使うときは、それぞれ別の番号に",
"it becomes valid with RESTART NOW below": "下の「今すぐ再起動」で切り替わります", "RESTART NOW": "今すぐ再起動", "for the new number": "新しい番号にします"})
JA.update({"CALL SIRI": "Siri を呼ぶ", "plays your recording to the iPhone, then looks for its Wi-Fi": "録音した声を iPhone に聞かせて、その Wi-Fi を探します",
           "first put your recording in: bluetti.local/voice": "先にブラウザで録音を入れてください：bluetti.local/voice",
           "CALL SIRI BY ITSELF": "自動で Siri を呼ぶ", "when the phone's Wi-Fi is not there: up to 3 times, not at night": "スマホの Wi-Fi が見つからないとき、最大 3 回。夜は鳴らしません"})
JA.update({"CALL SIRI BY BLUETOOTH": "Bluetooth で Siri を呼ぶ", "as a headset's button does, then asks for the hotspot by voice  (trial)": "ヘッドセットのふりで呼び、声も Bluetooth で送ります（試験）",
           "called": "呼びました", "did not work": "できませんでした"})
JA.update({
"HANDS-FREE": "ハンズフリー",
"pairing with the iPhone, to call Siri": "iPhone とのペアリング（Siri を呼ぶため）",
"paired": "登録済み", "not paired": "未登録",
"DONGLE AS HANDS-FREE": "ドングルをハンズフリー機器にする",
"only wakes the iPhone's hotspot by Siri, no net over Bluetooth": "Siri でテザリングを起こすだけ。BT テザリングは使いません",
"not near": "iPhone が近くにない", "in a call": "通話中",
"Paired: links only while it calls Siri": "登録済み：Siri を呼ぶときだけつなぎます",
"CALL SIRI": "Siri を呼ぶ",
"1. If the iPhone already lists this Tab5: Settings > Bluetooth > (i) > Forget This Device.": "1. iPhone に前の登録があれば先に消す：設定 → Bluetooth → ⓘ →「このデバイスの登録を解除」",
"2. PAIR IPHONE, keep Settings > Bluetooth open on the iPhone, then tap the iPhone in the list here. Compare the number and press YES on both.": "2.「ペアリング」を押し、iPhone の 設定 → Bluetooth を開いたまま、この画面の一覧で iPhone を選ぶ。番号が同じなら両方で「はい」",
})
JA.update({
"SHARING ON": "共有をオン", "SHARING OFF": "共有をオフ",
"SHARING OFF AT HOME": "家に着いたら共有をオフ",
"after 1 minute on the home Wi-Fi Siri switches it off, silently": "自宅の Wi-Fi に 1 分つながったら、Siri に無音で頼みます",
})
JA.update({"when there is no net, day and night, silently": "ネットがないとき、昼も夜も無音で呼びます"})
JA.update({
"automatic": "自動（自宅を優先）",
"home Wi-Fi when it is there, else the iPhone's, woken by Siri": "自宅の Wi-Fi があれば自宅、なければ Siri で起こした iPhone",
"Wi-Fi, waking the iPhone's hotspot, Siri": "Wi-Fi、iPhone のテザリングを起こす、Siri",
"home, iPhone, waking its hotspot, which one to use": "自宅、iPhone、テザリングを起こす、切り替え",
})
JA.update({
"HANDS-FREE & SIRI": "ハンズフリーと Siri",
"Siri switches the iPhone's hotspot on and off": "iPhone のテザリングを Siri でオン・オフします",
"PAIRING": "iPhone とのペアリング",
"once: the iPhone gets to know the Tab5 as hands-free": "最初に 1 回だけ。Tab5 をハンズフリー機器として登録します",
"Siri is asked over Bluetooth, now": "今すぐ Bluetooth で Siri に頼みます",
})

JA.update({
"LINKED >": "連携 >",
"LINKED DEVICES >": "連携中の機器 >",
"LINKED DEVICES": "連携中の機器",
"other Tab5s and standalone CoreS3s, over Bluetooth": "ほかの Tab5 と単体版の CoreS3（Bluetooth で直接）",
"LINK A TAB5 >": "Tab5 を連携する >",
"LINK A TAB5": "Tab5 を連携する",
"LINK WITH A TAB5": "Tab5 との連携",
"LINK WITH OTHER TAB5s": "ほかの Tab5 と連携",
"see and switch their units here, without any Wi-Fi": "相手の号機をここで見て操作します。Wi-Fi は不要",
"Nothing linked yet.\nTab5: LINK A TAB5 below, on both.\nCoreS3: Wi-Fi > TAB5 on it, then tap it in DEVICE > NEARBY.": "まだ連携していません。\nTab5：下の「Tab5 を連携する」を両方で開きます。\nCoreS3：CoreS3 の Wi-Fi > TAB5 のあと、機器 > 近くの号機 でタップ。",
"no unit is connected to that Tab5": "その Tab5 につながっている号機はありません",
"link it again": "連携し直してください",
"1. Open this page on both Tab5s\n2. Tap the other one in the list, on one of the two\n3. Compare the number and tap YES on the other": "1. 両方の Tab5 でこの画面を開く\n2. 片方で、下に出た相手をタップ\n3. 番号が同じか見て、もう片方で「はい」",
"Looking for the other Tab5...": "相手の Tab5 を探しています...",
"linked before - tap to link again": "前に連携済み。タップで連携し直し",
"Is the same number on the other Tab5?": "相手の Tab5 にも同じ番号が出ていますか？",
"Linked. Its units appear in ALL UNITS in a moment.": "連携しました。まもなく全号機の画面に相手の号機が出ます。",
"Not linked.": "連携しませんでした。",
"Compare the number with the other Tab5 and tap YES there.": "相手の Tab5 と番号が同じなら、相手側で「はい」を押してください。",
"Refused on the other Tab5.": "相手の Tab5 で断られました。",
"Could not reach the other Tab5. Open LINK A TAB5 there and try again.": "相手の Tab5 につながりません。相手で「Tab5 を連携する」を開いて、もう一度。",
"The other Tab5 is not waiting. Open LINK A TAB5 there first, then try again.": "相手の Tab5 が待っていません。相手で「Tab5 を連携する」を開いてから、もう一度。",
"The two Tab5s speak over Bluetooth directly, without any Wi-Fi. No password is copied.": "2 台は Bluetooth で直接話します。Wi-Fi は使いません。パスワードは渡しません。",
"No free Bluetooth link: units take them all. One is needed. Forget a unit in DEVICE (or switch one off), then try again.": "Bluetooth の空きがありません（号機で満員）。1 つ必要です。機器で号機を 1 台削除するか、1 台の電源を切ってから、もう一度。",
"4 devices are linked. Forget one first (LINKED >).": "連携できるのは 4 台までです。先に 1 台削除してください（連携 >）。",
"another Tab5": "ほかの Tab5",
"its graphs are on that Tab5": "グラフは相手の Tab5 で見られます",
})
BIG.append("LINKED DEVICES"); BIG.append("LINK A TAB5"); BIG.append("LINK WITH A TAB5")
JA.update({
"Tab5 %s asks to be linked": "Tab5 %s から連携の申し込み",
"This Tab5: %s": "この Tab5：%s",
})
JA.update({
"LINK TAB5s / STICKS3": "ほかの Tab5・stick と連携",
"other Tab5s and the StickS3 light, without any Wi-Fi": "Bluetooth で直接つなぎます。Wi-Fi は不要",
"other Tab5s, StickS3 lights and standalone CoreS3s, over Bluetooth": "ほかの Tab5・stick の照明・単体版の CoreS3（Bluetooth で直接）",
"StickS3 %s asks to be linked": "stick %s から連携の申し込み",
"Is the same number on the stick?": "stick にも同じ番号が出ていますか？",
"Linked. The stick follows LIGHT on this Tab5.": "連携しました。この Tab5 の「ライト」のとおりに光ります。",
"StickS3: hold its big button now": "stick：大きいボタンを長押し",
"STICKS3 LIGHT": "stick の照明",
"Program: external light without a cable": "プログラム：外部照明（ケーブルなし）",
"SWITCH TO STICKS3 LIGHT": "stick の照明へ切替",
"Done. Press the stick's side button once.": "完了。stick の横のボタンを 1 回押してください。",
"Erases the program now on the stick. Write the light program?": "stick の今のプログラムを消します。照明を書き込みますか？",
"4. Then link it: SETTINGS > LINK TAB5s / STICKS3 > LINK A TAB5, and follow the stick's screen.": "4. 設定の「ほかの Tab5・stick と連携」→「Tab5 を連携する」を開き、stick の画面の案内どおりに。",
})
BIG.append("STICKS3 LIGHT")
JA.update({"StickS3: linked": "stick：連携中", "StickS3: not in reach": "stick：届いていません"})
JA.update({
"SPEAK": "話す",
"VOICE COMMAND": "声で操作",
"speak to this Tab5: units, light, hotspot": "この Tab5 に話して、号機・照明・テザリングを操作",
"Speak now": "話してください",
"For example:": "たとえば：",
"\"Unit 1, AC off\"": "「1号機のAC切って」",
"\"Unit 2, DC on\"": "「2号機のDCオン」",
"\"What is left in unit 3\"": "「3号機の残量は」",
"\"Brightness 5\"": "「明るさ5」",
"\"Hotspot on\"": "「テザリングをオン」",
"Understanding...": "聞き取っています...",
"Heard:": "聞こえた言葉：",
"DO IT NOW": "すぐ実行",
"units of this Tab5 were switched": "台を切り替えました",
"is so already": "すでにその状態です",
"has no such switch": "この機器では使えません",
"not understood": "分かりませんでした",
"no such unit": "その号機は登録されていません",
"brightness of the external light": "外部照明の明るさ",
"the dongle is not set up for Siri": "ドングルの Siri の準備ができていません",
"Siri is asked: hotspot on": "Siri にテザリングのオンを頼みました",
"Siri is asked: hotspot off": "Siri にテザリングのオフを頼みました",
"no internet": "インターネットにつながっていません",
"the key is not accepted": "キーが正しくありません",
"the service's limit is reached, try later": "無料枠の上限です。しばらくしてからもう一度",
"the speech service cannot be reached": "聞き取りサービスにつながりません",
"the answer was not understood": "サービスの返事が読めませんでした",
"the microphone does not start": "マイクが動きません",
"the microphone gave no sound": "マイクの音が来ません",
"nothing was heard": "声が聞こえませんでした",
"the speaker is in use": "スピーカーを使っています",
"the Tab5 is being updated": "Tab5 の更新中です",
"not enough memory": "メモリが足りません",
"the speech service answered %d": "サービスのエラー：%d",
"Ready. SPEAK is at the bottom left.": "準備ができました。左下の「話す」を押します。",
"Needs a key of a speech service (Groq: free, no card)": "聞き取りサービスのキーが必要です（Groq：無料）",
"Enter it with a phone on the same Wi-Fi:": "同じ Wi-Fi のスマホで登録：",
"The sentence after SPEAK, a few seconds, is sent to that service. Nothing is recorded otherwise, and nothing is kept on the Tab5.": "「話す」を押したあとの数秒の声だけを、そのサービスに送ります。ほかの時は録音しません。Tab5 には残りません。",
"号機明暗点消灯切入止全部残量次照電気付開始停共有何状態一二三四五六七八九十番池交直流最大少視聴合": "号機明暗点消灯切入止全部残量次照電気付開始停共有何状態一二三四五六七八九十番池交直流最大少視聴合",
"あいうえおかきくけこさしすせそたちつてとなにぬねのはひふへほまみむめもやゆよらりるれろわをんがぎぐげござじずぜぞだぢづでどばびぶべぼぱぴぷぺぽぁぃぅぇぉっゃゅょ": "あいうえおかきくけこさしすせそたちつてとなにぬねのはひふへほまみむめもやゆよらりるれろわをんがぎぐげござじずぜぞだぢづでどばびぶべぼぱぴぷぺぽぁぃぅぇぉっゃゅょ",
"アイウエオカキクケコサシスセソタチツテトナニヌネノハヒフヘホマミムメモヤユヨラリルレロワヲンガギグゲゴザジズゼゾダヂヅデドバビブベボパピプペポァィゥェォッャュョー、。？！": "アイウエオカキクケコサシスセソタチツテトナニヌネノハヒフヘホマミムメモヤユヨラリルレロワヲンガギグゲゴザジズゼゾダヂヅデドバビブベボパピプペポァィゥェォッャュョー、。？！",
})
for _k in ["VOICE COMMAND","Speak now","Understanding...","DO IT NOW","units of this Tab5 were switched","is so already","has no such switch","not understood","no such unit","brightness of the external light","the dongle is not set up for Siri","Siri is asked: hotspot on","Siri is asked: hotspot off","no internet","the key is not accepted","the service's limit is reached, try later","the speech service cannot be reached","the answer was not understood","the microphone does not start","the microphone gave no sound","nothing was heard","the speaker is in use","the Tab5 is being updated","not enough memory","the speech service answered %d","not connected","CANCEL","ALL UNITS"]: BIG.append(_k)
JA.update({
"CALL BY NAME": "名前で呼ぶ",
"ON (easily)": "オン（反応しやすく）",
"Getting ready: %d%%": "準備中：%d%%",
"Listening for its name": "呼びかけを待っています",
"Starting...": "起動中...",
"Works without pressing SPEAK": "「話す」を押さずに使えます",
"RETRY": "もう一度",
"the words could not be fetched": "言葉のデータを取れませんでした",
"download incomplete, try again": "ダウンロードが途中で切れました。もう一度",
"no room in the flash": "保存する空きがありません",
"the flash did not take it": "保存できませんでした",
"the stored words are damaged": "保存したデータが壊れています",
"the words do not start": "呼びかけの機能が動きません",
"Only the sentence after SPEAK or the name is sent to that service. The name is listened for on the Tab5 itself; other talk does not leave it and is not kept.": "そのサービスに送るのは、「話す」か呼びかけのあとのひとことだけです。呼びかけは Tab5 の中だけで聞き分けます。ほかの会話は外に出ず、残りません。",
"アイリスへいのんちゃ": "アイリスへいのんちゃ",
})
JA.update({"fit %d of %d": "合い具合 %d / %d", "TEST": "テスト"})
JA.update({"Rests while an update is downloaded": "更新のダウンロード中は休みます"})
JA.update({"Fit now": "合い具合", "Called from": "反応する点数", "Testing...": "テスト中..."})
JA.update({"operate it from the phone's browser": "スマホのブラウザで操作する"})
JA.update({"write the external light program to a StickS3": "StickS3 に外部照明のプログラムを書き込む"})
JA.update({
"TASKS": "タスク", "%d tasks at the same time": "%d 個のタスクが同時に動いています", "Measuring...": "測定中...",
"Core %d   %d%%": "コア %d   %d%%", "Core 0   -": "コア 0   -", "Core 1   -": "コア 1   -",
"Memory free: fast %d KB (largest piece %d KB), large %d.%d MB": "メモリの空き：速い方 %d KB（一番大きい塊 %d KB）、大きい方 %d.%d MB",
"Name": "名前", "What it does": "役目", "Core": "コア", "Stack left": "余裕（最小）",
"units over the dongle / sub unit": "号機の読み取り（ドングル・子機）", "units over the Tab5's radio": "号機の読み取り（Tab5 の電波）",
"Bluetooth dongle": "Bluetooth ドングル", "Bluetooth of the Tab5": "Tab5 の Bluetooth", "link with Tab5s / StickS3": "ほかの Tab5・stick との連携",
"voice command": "声の操作", "listening for the name": "呼びかけの聞き分け", "speaker": "スピーカー", "microphone / speaker": "マイク・スピーカー",
"screen": "画面", "touch": "タッチ", "light sensor (camera)": "明るさセンサー（カメラ）", "waking the hotspot": "テザリングの入り切り",
"network": "ネットの通信", "browser pages": "ブラウザの画面", "sharing the net": "ネットの共有", "link to the C6 (radio)": "電波の部品（C6）との通信",
"sub unit on USB": "USB の子機", "outside temperature": "外気温", "update": "更新", "writing a stick / CoreS3": "stick・CoreS3 への書き込み",
"sending logs": "ログの送信", "timers": "タイマー", "events": "出来事の受け渡し", "between the cores": "コアどうしの連絡",
})
BIG.append("TASKS")
JA.update({
"RING THE IPHONE": "iPhone を鳴らす", "\"Where is the iPhone\"": "「iPhoneどこ」", "Calling the iPhone...": "iPhone を呼んでいます...",
"It rings now. Stop the timer on the iPhone when found": "まもなく鳴ります。見つけたら iPhone のタイマーを止めてください",
"the iPhone is not near": "iPhone が近くにいません", "Siri is busy, try again in a moment": "Siri が使用中です。少し待ってもう一度",
})
JA.update({"car audio has it": "車のオーディオ側"})
JA.update({"Another device may hold it (Display1, Charger 1, app). Or switch its Bluetooth off and on (AORA300: P06).": "ほかの機器（Display1、Charger 1、アプリ）がつかんでいるかも。だめなら号機のBluetoothを切って入れ直す（AORA300はP06）。"})
JA.update({"(saved password)": "（保存済み）"})
