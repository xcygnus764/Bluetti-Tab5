# -*- coding: utf-8 -*-
"""
Regenerate the BLUETTI Tab5 controller guide PDFs (easy / advanced / log).

The guides are living docs; this script is the single source. Run:
    python scripts/make_guides.py
Output (repo root): BLUETTI-Tab5-easy-guide.pdf, -advanced-guide.pdf, -log-guide.pdf

Japanese text uses ReportLab's built-in CID font (no external TTF needed).
Content model is a list of blocks; the table of contents is built from the
('h', ...) headings automatically.
"""
import os
from reportlab.lib.pagesizes import A4
from reportlab.lib.units import mm
from reportlab.lib import colors
from reportlab.lib.styles import ParagraphStyle
from reportlab.pdfbase import pdfmetrics
from reportlab.pdfbase.ttfonts import TTFont
from reportlab.platypus import (BaseDocTemplate, PageTemplate, Frame, Paragraph,
    Spacer, Table, TableStyle, PageBreak, CondPageBreak, KeepTogether)

# Embed a Japanese TTF so the PDFs are self-contained (render and print the same
# everywhere, no reliance on the viewer having an Adobe-Japan1 CMap).
_JP_CANDIDATES = [
    '/usr/share/fonts/opentype/ipafont-gothic/ipag.ttf',
    '/usr/share/fonts/truetype/ipafont-gothic/ipag.ttf',
    '/usr/share/fonts/opentype/ipaexfont-gothic/ipaexg.ttf',
]
_JP_PATH = next((p for p in _JP_CANDIDATES if os.path.exists(p)), None)
if not _JP_PATH:
    raise SystemExit('No Japanese TTF found: ' + ', '.join(_JP_CANDIDATES))
pdfmetrics.registerFont(TTFont('JP', _JP_PATH))
pdfmetrics.registerFontFamily('JP', normal='JP', bold='JP', italic='JP', boldItalic='JP')
FONT = 'JP'

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FW_LINE_VER = "fw 2027-01-01.194247（リリース版）"

# ---- palette ----
INK     = colors.HexColor('#1f2a37')
MUTED   = colors.HexColor('#5b6b7b')
ACCENT  = colors.HexColor('#f5b53a')   # amber (matches the device UI)
TEAL    = colors.HexColor('#0e6b7a')
RULE    = colors.HexColor('#cfd8df')
HEADBG  = colors.HexColor('#eef3f6')
CALLBG  = colors.HexColor('#fbf3e0')
CALLBD  = colors.HexColor('#e7c667')

# ---- styles ----
S = {
 'title':   ParagraphStyle('title', fontName=FONT, fontSize=26, leading=32, textColor=TEAL),
 'ptype':   ParagraphStyle('ptype', fontName=FONT, fontSize=10.5, leading=15, textColor=MUTED),
 'gtitle':  ParagraphStyle('gtitle', fontName=FONT, fontSize=15, leading=20, textColor=INK),
 'lead':    ParagraphStyle('lead', fontName=FONT, fontSize=10.5, leading=16, textColor=INK),
 'fw':      ParagraphStyle('fw', fontName=FONT, fontSize=8.5, leading=13, textColor=MUTED),
 'h1':      ParagraphStyle('h1', fontName=FONT, fontSize=14.5, leading=19, textColor=TEAL,
                           spaceBefore=14, spaceAfter=6),
 'body':    ParagraphStyle('body', fontName=FONT, fontSize=10.2, leading=16.5, textColor=INK,
                           spaceAfter=5),
 'bullet':  ParagraphStyle('bullet', fontName=FONT, fontSize=10.2, leading=16, textColor=INK,
                           leftIndent=12, bulletIndent=1, spaceAfter=3),
 'th':      ParagraphStyle('th', fontName=FONT, fontSize=9.3, leading=13, textColor=INK),
 'td':      ParagraphStyle('td', fontName=FONT, fontSize=9.3, leading=13.5, textColor=INK),
 'ctitle':  ParagraphStyle('ctitle', fontName=FONT, fontSize=10, leading=15, textColor=colors.HexColor('#8a6a12')),
 'cbody':   ParagraphStyle('cbody', fontName=FONT, fontSize=9.6, leading=15, textColor=INK),
 'toc':     ParagraphStyle('toc', fontName=FONT, fontSize=10, leading=17, textColor=INK),
 'foot':    ParagraphStyle('foot', fontName=FONT, fontSize=7.6, leading=10, textColor=MUTED),
}

MARGIN = 18 * mm
PAGE_W, PAGE_H = A4
CONTENT_W = PAGE_W - 2 * MARGIN


def esc(t):
    return t.replace('&', '&amp;').replace('<', '&lt;').replace('>', '&gt;')


def para(text, style='body'):
    return Paragraph(esc(text), S[style])


def bullets(items):
    out = []
    for it in items:
        out.append(Paragraph('• ' + esc(it), S['bullet']))
    return out


def table(headers, rows, colw):
    data = []
    if headers:
        data.append([Paragraph('<b>' + esc(h) + '</b>', S['th']) for h in headers])
    for r in rows:
        data.append([Paragraph(esc(c), S['td']) for c in r])
    cw = [w * mm for w in colw]
    t = Table(data, colWidths=cw, repeatRows=1 if headers else 0)
    st = [
        ('VALIGN', (0, 0), (-1, -1), 'TOP'),
        ('LINEBELOW', (0, 0), (-1, -1), 0.4, RULE),
        ('LINEBEFORE', (0, 0), (-1, -1), 0.4, RULE),
        ('LINEAFTER', (-1, 0), (-1, -1), 0.4, RULE),
        ('LINEABOVE', (0, 0), (-1, 0), 0.4, RULE),
        ('TOPPADDING', (0, 0), (-1, -1), 5),
        ('BOTTOMPADDING', (0, 0), (-1, -1), 5),
        ('LEFTPADDING', (0, 0), (-1, -1), 7),
        ('RIGHTPADDING', (0, 0), (-1, -1), 7),
    ]
    if headers:
        st.append(('BACKGROUND', (0, 0), (-1, 0), HEADBG))
    t.setStyle(TableStyle(st))
    return t


def callout(title, body):
    inner = [Paragraph('<b>' + esc(title) + '</b>', S['ctitle']),
             Spacer(0, 2), Paragraph(esc(body), S['cbody'])]
    t = Table([[inner]], colWidths=[CONTENT_W])
    t.setStyle(TableStyle([
        ('BACKGROUND', (0, 0), (-1, -1), CALLBG),
        ('LINEBEFORE', (0, 0), (0, -1), 3, ACCENT),
        ('BOX', (0, 0), (-1, -1), 0.4, CALLBD),
        ('TOPPADDING', (0, 0), (-1, -1), 8),
        ('BOTTOMPADDING', (0, 0), (-1, -1), 8),
        ('LEFTPADDING', (0, 0), (-1, -1), 11),
        ('RIGHTPADDING', (0, 0), (-1, -1), 10),
    ]))
    return t


def render_blocks(blocks):
    flow = []
    for b in blocks:
        kind = b[0]
        if kind == 'h':
            flow.append(CondPageBreak(42))
            flow.append(Paragraph(esc(b[1]), S['h1']))
        elif kind == 'p':
            flow.append(para(b[1]))
        elif kind == 'b':
            flow.extend(bullets(b[1]))
            flow.append(Spacer(0, 3))
        elif kind == 't':
            flow.append(Spacer(0, 2))
            flow.append(table(b[1], b[2], b[3]))
            flow.append(Spacer(0, 6))
        elif kind == 'c':
            flow.append(Spacer(0, 2))
            flow.append(callout(b[1], b[2]))
            flow.append(Spacer(0, 6))
        elif kind == 'pb':
            flow.append(PageBreak())
    return flow


def toc_flow(blocks):
    heads = [b[1] for b in blocks if b[0] == 'h']
    n = len(heads)
    half = (n + 1) // 2
    left, right = heads[:half], heads[half:]
    rows = []
    for i in range(half):
        l = left[i] if i < len(left) else ''
        r = right[i] if i < len(right) else ''
        rows.append([Paragraph(esc(l), S['toc']), Paragraph(esc(r), S['toc'])])
    t = Table(rows, colWidths=[CONTENT_W * 0.5, CONTENT_W * 0.5])
    t.setStyle(TableStyle([
        ('VALIGN', (0, 0), (-1, -1), 'TOP'),
        ('TOPPADDING', (0, 0), (-1, -1), 1),
        ('BOTTOMPADDING', (0, 0), (-1, -1), 1),
        ('LEFTPADDING', (0, 0), (0, -1), 0),
        ('LEFTPADDING', (1, 0), (1, -1), 10),
    ]))
    return t


def build_guide(outfile, guide_title, footer_name, lead_text, cover_notes, fw_line, blocks):
    story = []
    # ---- cover ----
    story.append(Spacer(0, 6))
    story.append(Paragraph('M5Stack Tab5 (ESP32-P4) 用 BLUETTI コントローラー', S['ptype']))
    story.append(Spacer(0, 10))
    story.append(Paragraph('Display Plus', S['title']))
    story.append(Spacer(0, 3))
    story.append(Paragraph(esc(guide_title), S['gtitle']))
    story.append(Spacer(0, 8))
    story.append(Paragraph(esc(lead_text), S['lead']))
    story.append(Spacer(0, 16))
    story.append(toc_flow(blocks))
    story.append(Spacer(0, 16))
    for cn in cover_notes:
        if cn[0] == 'p':
            story.append(para(cn[1]))
        elif cn[0] == 'c':
            story.append(callout(cn[1], cn[2]))
            story.append(Spacer(0, 6))
    story.append(Spacer(0, 10))
    story.append(Paragraph(esc(fw_line), S['fw']))
    story.append(PageBreak())
    # ---- body ----
    story.extend(render_blocks(blocks))

    doc = BaseDocTemplate(outfile, pagesize=A4,
                          leftMargin=MARGIN, rightMargin=MARGIN,
                          topMargin=18 * mm, bottomMargin=16 * mm, title=guide_title)
    frame = Frame(MARGIN, 16 * mm, CONTENT_W, PAGE_H - 34 * mm, id='main',
                  leftPadding=0, rightPadding=0, topPadding=0, bottomPadding=0)

    def footer(canvas, d):
        canvas.saveState()
        canvas.setStrokeColor(RULE)
        canvas.setLineWidth(0.4)
        y = 13 * mm
        canvas.line(MARGIN, y, PAGE_W - MARGIN, y)
        canvas.setFont(FONT, 7.6)
        canvas.setFillColor(MUTED)
        canvas.drawString(MARGIN, y - 4.2 * mm,
                          'Display Plus（BLUETTI コントローラー・M5Stack Tab5 版） — ' + footer_name)
        canvas.drawRightString(PAGE_W - MARGIN, y - 4.2 * mm, str(d.page))
        canvas.restoreState()

    doc.addPageTemplates([PageTemplate(id='t', frames=[frame], onPage=footer)])
    doc.build(story)
    print('wrote', outfile)


# =========================================================================
#  EASY GUIDE
# =========================================================================
EASY = [
 ('h', '1. できること'),
 ('b', [
   'BLUETTI のポータブル電源に Bluetooth で直接つなぎます。スマホ・Wi-Fi・インターネットは不要です。',
   'AORA300（Elite 300）・AORA10・AORA100・AORA100mini・AC2A・AC60・AC60P・AC200L・AC240・AC50B・Pioneer Na と走行充電器 Charger 1・Charger 2 に対応し、暗号化前の旧世代機にも自動で対応します。',
   '残量（%）、AC と DC の入力・出力（W）、残り電力量（Wh）を大きく表示します。',
   'AC 出力と DC 出力をタッチでオン／オフできます（DC のオフは誤操作防止のため5秒長押し）。',
   '最大 3号機 まで登録し、全台に同時接続します。左のサイドバーで待ち時間なしに表示を切り替えられます。',
   '充電／放電／待機の状態、本体が計算した「あと何時間」（LEFT／FULL）を表示します。',
   '直近1時間・満充電からの合計・電池側の電圧とWを、中段パネルのタップで切り替えます。',
   'セルごとの電圧をバーで並べる CELL 画面で、電池の状態（ばらつき）を確認できます。',
   'AORA 機種では、充電上限・放電下限・充電モード・パワーリフティング・画面消灯時間・ECO を本体から設定できます。',
   'ポータブル電源の本体ボタンやスマホで AC / DC を切り替えた場合も、数秒で画面に反映されます。',
   'Wi-Fi（iPhone のテザリングなど）につなぐと、Siri やスマホのブラウザからも操作できます（初期状態ではオフ）。',
   'Wi-Fi 経由で、本体だけで新しい版に更新できます（OTA）。PC は不要で、SETTINGS の FIRMWARE 画面から行います。',
   '画面上部を左右にスライドして明るさを調整できます。Tab5 本体の電池残量・充電状態・実測電流（mA）も上部に表示します。充電の ON/OFF は SETTINGS 画面のスイッチ（長押しで切替・既定オン）で行えます。',
   'microSD カードを挿すと、設定の自動バックアップと1分ごとの記録（CSV）、日・月・年の統計グラフができます。新しい版にしても設定が自動で戻ります。',
   'ボタン操作や操作不可のときに音が鳴ります（音量は設定で変更・消音できます）。',
 ]),

 ('h', '2. 用意するもの'),
 ('t', ['もの', '説明'], [
   ['M5Stack Tab5', 'ESP32-P4 搭載・5インチ 1280×720。「Tab5 Kit（型番 K145）」は電池付属、本体のみの「Tab5（型番 C145）」は電池なし。'],
   ['電池（別売り）', 'NP-F550（2S リチウムイオン、7.4V / 2000mAh・14.8Wh、着脱式）。本体のみを買った場合は別途購入が必要。NP-F550 は一般的なカメラ用互換電池として入手できます。USB 給電だけでも動きます。'],
   ['USB-C ケーブル', 'データ通信対応のもの。充電専用ケーブルでは書き込めません。'],
   ['PC（Chrome / Edge）', 'Windows / Mac。ブラウザで書き込みます。最初の書き込みのときだけで、以降は Wi-Fi の OTA で PC 不要。'],
   ['BLUETTI ポータブル電源', '動作確認済み：AORA300（Elite 300）・AORA10・AORA100・AORA100mini・AC2A・AC60・AC60P・AC200L・AC240・AC50B・Pioneer Na、走行充電器 Charger 1・Charger 2（充電電圧・最大 W・逆充電の設定も可）。AC180 はおそらく対応（未確認）。暗号化前の旧世代機にも自動対応（他機種は未確認）。'],
   ['microSD カード（必須）', '32GB 以下・FAT32。設定のバックアップ、記録、不具合を調べるログ、更新に使います。入っていないと、起動時に案内が出て、挿すまで消えません。'],
 ], [42, 132]),

 ('h', '3. Tab5 に書き込む（初回）'),
 ('p', '初回だけ、PC のブラウザ（Chrome / Edge）から USB でそのまま書き込みます。ソフトのインストールは不要です。一度書き込めば、次からは Wi-Fi の OTA（14章）で更新できます。'),
 ('c', '書き込みページ（PC の Chrome / Edge で開く）', 'https://xcygnus764.github.io/Bluetti-Tab5/flash.html'),
 ('b', [
   '上のページを、パソコンの Chrome か Edge で開きます（スマホ・Safari・Firefox は非対応）。',
   'Tab5 を USB-C ケーブルで PC につなぎます（データ通信対応のケーブル）。',
   '「書き込む（INSTALL）」ボタンを押し、出てきた一覧から Tab5 のポートを選びます。ポート選択は途中で2回出ることがありますが、どちらも同じ Tab5 のポートを選べば大丈夫です（ESP32-P4 の仕様で、書き込み中に USB がつなぎ直されるため）。',
   '書き込みが終わるまで待ちます（1〜2分）。途中で USB を抜かないでください。',
   '完了すると BLUETTI コントローラーの画面が出ます。登録済みの号機・設定は残ります。',
 ]),
 ('c', '対応ブラウザとうまくいかないとき', 'ブラウザ書き込みはパソコンの Chrome / Edge のみ対応です（Web Serial を使うため、スマホ・Safari・Firefox は不可）。ポートが一覧に出ないときは、データ通信対応のケーブルか確認し、別のケーブル・別の USB 口を試します。途中で失敗しても、もう一度このページから書き込めば直ります（USB で焼ける限り文鎮にはなりません）。'),
 ('c', '新しい版が出たとき', '一番かんたんなのは Wi-Fi 経由の OTA 更新です（14章）。SETTINGS の FIRMWARE 画面で CHECK → UPDATE NOW を押すだけで、登録号機・設定はそのまま新しい版になります。ブラウザで焼き直す場合は、上と同じ手順でもう一度書き込みます。'),

 ('h', '4. 初回起動と号機の登録'),
 ('c', '公式アプリとは同時につながりません', 'ポータブル電源は BLUETTI 公式アプリと Tab5 に同時接続できません。公式アプリの Bluetooth 接続を解除してアプリを完全に終了し、公式アプリで設定した Wi-Fi 接続も解除してください。'),
 ('b', [
   'ポータブル電源の電源を入れ、Tab5 の近くに置きます。',
   'Tab5 を起動すると、未登録なので NEARBY（近くの機器）が開き、見つかった BLUETTI が並びます。',
   '登録したい行をタップします。空いている一番小さい番号で登録されます。',
   '他に登録する号機があれば続けてタップします（最大3号機）。',
   'DONE でメイン画面へ。右上が PAIRING を経て接続されれば完了です（初回は10秒前後）。',
 ]),

 ('h', '5. メイン画面の見方'),
 ('p', '画面は横向き（1280×720）です。上から順に、ステータスバー・号機の見出し・6マスの情報・中段パネル・AC/DC/LED ボタン、左にサイドバーがあります。'),
 ('p', 'ステータスバー（最上段）'),
 ('t', ['表示', '意味'], [
   ['時刻・日付', '内蔵時計。Wi-Fi 接続時やブラウザを開いたときに自動で合います。'],
   ['WiFi x.x.x.x', 'Wi-Fi 接続中の IP アドレス（Siri・ブラウザから操作できる状態）。オフのときは出ません。'],
   ['BAT ○% CHG', 'Tab5 本体の電池残量。給電中は緑で CHG、残り少ないと橙。'],
   ['BLE ●●○○', '登録号機の接続状態（点の数＝接続中の台数）。'],
 ], [42, 132]),
 ('c', '明るさの調整', 'ステータスバーを左右にスライドすると画面の明るさが変わります（指を離すと保存）。周りが暗くなると、Tab5 のカメラで測った明るさに合わせて自動で暗い背景・暗めの明るさに切り替わります（区切りの値は「明るさの切り替え」画面で設定）。SETUP でも設定できます。'),
 ('p', '号機の見出し（2段目）'),
 ('b', [
   '「Unit N - 機種名」：表示中の号機の番号と機種。',
   '大きな ％：ポータブル電源の残量（本体表示と同じ値）。',
   '状態：CHARGING（充電中・緑）／ DISCHARGING（放電中・水色）／ IDLE（待機）。',
   '右上の時間：放電中は LEFT（使い切るまで）、充電中は FULL（満充電まで）、待機は IDLE。24時間以上は「1d 5」＝1日5時間。先頭に ~ が付くときは本機の推定値です。',
 ]),
 ('p', '6マスの情報'),
 ('t', ['マス', '内容'], [
   ['REMAIN', '残り電力量（Wh）。'],
   ['AC IN / AC OUT', 'AC の入力 W ／ 出力 W。'],
   ['DC IN / DC OUT', 'DC の入力 W（ソーラー・車など）／ 出力 W。'],
   ['TEMP', '電池温度（対応機種のみ、℃）。'],
 ], [42, 132]),
 ('p', '中段パネル（タップで切替）。タップするたびに HOUR → TOTAL → CELL と切り替わります（7章）。CELL 表示のときに出る「CELL >」ボタンで、セルごとの電圧画面を開けます（15章）。'),
 ('p', '下段ボタン・サイドバー'),
 ('b', [
   '下段：AC ／ DC ／ LED（照明のある機種のみ）。灰＝オフ、緑＝オン。',
   '左サイドバー：号機切替（上部のタイル、点は登録台数）、STATS（統計）、SETUP（設定）、LIGHT（外部照明）、DEVICE（号機一覧）。',
 ]),

 ('h', '6. 操作一覧'),
 ('t', ['操作', '動作'], [
   ['AC をタップ', 'AC 出力のオン／オフ。押した瞬間に表示が切り替わり、本体が受け付けなかった場合は元に戻り音が鳴ります。'],
   ['DC をタップ（オフのとき）', 'DC 出力をオン。'],
   ['DC を5秒長押し（オンのとき）', 'DC 出力をオフ。画面に大きくカウントダウンが出ます。途中で離すと取り消し。'],
   ['サイドバー上部の号機タイル', '次の登録号機へ表示を切り替え（1→2→…→8→1、空き番号は飛ばす）。全台つながったままなので待ち時間なし。'],
   ['号機タイルを長押し', '全台まとめ画面（ALL UNITS）を開く。各号機カードのボタン以外をタップでその号機に切替。5台以上あると横スワイプ、または画面右上の < > でページを切り替え。'],
   ['DEVICE ボタン', '号機一覧画面（8章）を開く。'],
   ['中段パネルをタップ', '電力量の表示モードを切り替え（HOUR → TOTAL → CELL）。'],
   ['ステータスバーを左右スライド', '画面の明るさを調整。'],
   ['STATS / SETUP / LIGHT', '統計画面／設定画面／外部照明の切替。'],
 ], [52, 122]),
 ('p', 'AC / DC / LED ボタンは、そのとき画面に表示している号機を操作します。照明のある機種（AORA10 など）は LIGHT ボタンが出て、押すたびに 消灯→クール→暖色→SOS と切り替わります。'),

 ('h', '7. 電力量の表示'),
 ('p', '6マスの REMAIN と、中段パネル（タップで切替）に電力量が出ます。数値はすべて Wh / W 表記です。'),
 ('t', ['中段モード', '上段', '下段'], [
   ['HOUR', '1H IN：直近1時間の入力（Wh）', '1H OUT：直近1時間の出力（Wh）'],
   ['TOTAL', 'TOTAL IN：前回100%になってからの入力合計', 'TOTAL OUT：同じく出力合計'],
   ['CELL', 'CELL：電池の電圧（V）', 'CELL IN / OUT：電池側の W（電圧×電流）。下の OUT との差が変換ロス'],
 ], [26, 74, 74]),
 ('p', '右上の LEFT／FULL は本体が計算した残り時間で、定格容量の設定が無くても表示されます（待機中は IDLE）。Siri の「残量は」の返事と bluetti.local のトップにも同じ時間が付きます。'),
 ('p', '計算のしかた（CoreS3 版と同じ方式）'),
 ('b', [
   '電池に実際に出入りした W（電池の電圧×電流）を積算します。充電か放電かは本体の状態（reg103）で判定します。',
   '電池の電圧・電流を返さない機種では、出力の W に待機電力の設定（9章）を上乗せして計算します。',
   '台形積分で、読み取り間隔が30秒を超えた分は数えません（再接続時の過大計上を防ぎます）。',
   'TOTAL と REMAIN は5分ごとに本体へ保存するので、再起動しても残ります。',
 ]),
 ('c', '100% になったとき', 'TOTAL の IN / OUT が 0 に戻り、REMAIN が定格容量にセットされます。その後は電池に出入りした量で増減します（定格容量より上にはなりません）。'),
 ('p', 'まだ一度も 100% を見ていないときは、最初だけ本体の％×定格容量で推定して数え始めます（REMAIN に ~ 推定表示）。次に 100% になった時点で正確な値に切り替わります。'),

 ('h', '8. 号機一覧（DEVICE）画面'),
 ('p', 'サイドバーの DEVICE を押すと開きます。「登録済み（REGISTERED）」と「近くの機器（NEARBY）」があります。'),
 ('p', 'REGISTERED（登録済み）'),
 ('b', [
   '行をタップ：その号機をメイン画面の表示対象にします。',
   'CAP：定格容量の設定（9章）。未設定だと黄色。',
   'W：待機電力（AC/DC）の設定（9章）。',
   'DEL：1回目で「OK?」に変わり、もう一度押すと削除。',
   'WIFI：Wi-Fi 画面へ（11章）。+ ADD：NEARBY 画面へ。DONE：メインへ戻る。',
   '登録が多いときは一覧を上下にドラッグしてスクロールします。',
 ]),
 ('p', 'NEARBY（近くの機器）'),
 ('b', [
   '見つかった BLUETTI が並びます。上下にドラッグしてスクロール。',
   '2段目は Bluetooth アドレスと電波の強さ（dBm、0 に近いほど近い）。',
   '行をタップすると、空いている一番小さい番号で登録します（最大3号機）。',
 ]),

 ('h', '9. 定格容量と待機電力の設定'),
 ('p', '定格容量（CAP）'),
 ('p', 'REMAIN の計算に使う容量（Wh）です。AORA300 は 3014Wh、AORA30mini は 288Wh、AC60 / AC60P は 403Wh、AORA10 は 128Wh が登録時に自動で入ります。それ以外の機種は 0（AUTO＝自動）なので、本体の仕様を見て入力してください。'),
 ('b', [
   '▲ / ▼：その桁だけを 0〜9 で上下します。5桁（0〜99999 Wh）、1Wh 単位。',
   'AUTO：容量を 0 に戻し、機種から自動取得する状態にします（0＝モデル標準値）。',
   '値を変えると、残量計はその場で本体の％から計算し直します。',
 ]),
 ('p', '待機電力（W）'),
 ('p', '電池の電圧・電流を返す機種（AORA300・AORA10 など）では使いません。それ以外の機種で、本体自身の消費（インバーターなど）を電力量計算に上乗せします。標準は AC 10W / DC 5W。'),
 ('p', '拡張バッテリーの容量（EXP BATTERY）'),
 ('p', '拡張バッテリーをつないでいる号機では、容量設定の右にある「EXP BATTERY」に拡張分の容量（Wh）を入力します。残量 Wh と残り時間は「本体＋拡張」の合計で計算します。初期値は 0（拡張なし）で、全機種に共通です。'),
 ('b', [
   'EXP BATTERY をタップすると、容量と同じ数字キーで Wh を入力できます。',
   '拡張バッテリー対応の号機（AC200L など）では、EXP BATTERY の下に「AUTO SUM」ボタンが出ます。押すと接続中の拡張パックを自動で読み取り、容量（B300K＝2765Wh など）を合計して EXP に入れます（約40秒）。手入力の手間が省けます。',
   '拡張バッテリーを外したときは 0 に戻してください（AUTO でも 0 になります）。',
 ]),

 ('h', '10. 音と音量'),
 ('p', '操作に合わせて短い音が鳴ります。SETUP の BEEP VOLUME スライダーで音量を変更・消音できます。'),
 ('t', ['音', '意味'], [
   ['タップ音', 'ボタンを押したとき。'],
   ['確定音', 'AC / DC / LED を切り替えたとき。'],
   ['エラー音', '操作が受け付けられなかったとき（AC FAILED など）。'],
 ], [42, 132]),

 ('h', '11. Wi-Fi と Siri で操作する'),
 ('p', 'Wi-Fi（iPhone のテザリングなど）につなぐと、スマホのブラウザや Siri から操作できます。初期状態ではオフです。'),
 ('p', 'Wi-Fi につなぐ'),
 ('b', [
   'SETUP または DEVICE → WIFI から、ネットワーク名（SSID）とパスワードを入力して接続します。',
   '接続できると、ステータスバーに IP アドレス（例 172.20.10.3）が出ます。',
 ]),
 ('c', '切れても自動で復帰', 'ルーターやテザリングが一時的に切れても、戻れば自動で再接続します。登録したネットワークは本体に保存され、消えません。'),
 ('p', 'ブラウザ（bluetti.local）。同じ Wi-Fi のスマホ・PC で http://bluetti.local/ を開くと、操作ページと次のリンクがあります。'),
 ('t', ['リンク', '内容'], [
   ['/settings', '定格容量・待機電力・表示・明るさ・Wi-Fi をまとめて設定。'],
   ['/api/days', 'Display Plus Home 用：SD にある日ごとの記録の一覧と大きさ（JSON）。Homeコードを入れた Tab5 だけが答えます。'],
   ['/api/csv?d=YYYYMMDD&from=N', 'Display Plus Home 用：その日の CSV を N バイト目から返す。X-File-Size に全体の大きさ。Homeコードを入れた Tab5 だけが答えます。'],
   ['/stats', 'SD の記録から作るグラフと集計（日・月・年）。'],
   ['/sd', 'SD の状態、記録ファイルのダウンロード、バックアップ・復元（12章）。'],
   ['/shortcuts', 'Siri 用ショートカット「電源」をワンタップで追加（QR コードも表示）。'],
 ], [42, 132]),
 ('p', 'Siri（「電源」ショートカット）。Safari で http://bluetti.local/shortcuts を開き、「電源 を追加」を押します。画面に出る QR コード（本体の SETUP 画面にも表示）を iPhone のカメラで読んでも追加できます。'),
 ('t', ['話す言葉', '動作'], [
   ['1号機〜3号機 / 次の号機', '表示する号機を切り替え。'],
   ['残量は', '表示中の号機の残量・残り Wh・AC/DC の状態を読み上げ。'],
   ['AC オン／AC オフ', '表示中の号機の AC を切り替え。'],
   ['DC オン／DC オフ', '表示中の号機の DC を切り替え。'],
   ['明るさ0〜明るさ10', '外部照明の明るさ（0 で消灯）。Grove - MOSFET 接続時のみ。'],
 ], [42, 132]),

 ('h', '12. SD カード（自動バックアップと記録）'),
 ('p', 'microSD カードを挿しておくと、設定と電力量を自動で保存し、1分ごとの記録も残します。新しい版にしても設定が自動で戻ります。32GB 以下・FAT32 のカードを使ってください。'),
 ('t', ['ファイル', '中身'], [
   ['SETTINGS.BAK', '登録号機・定格容量・待機電力・Wi-Fi・表示設定。変更の約20秒後と5分ごとに保存。'],
   ['DATA/年/月/YYYYMMDD.CSV', '1分ごとの記録：時刻・号機・残量・AC/DC 入出力 W・残り Wh・電池電圧/電流・温度など。年と月のフォルダに分かれます（例 DATA/2026/12/20261221.CSV）。Excel で開けます。'],
   ['LOGS/BOOT.TXT・EVENTS.TXT など', '起動・操作の履歴、通信の記録、レジスタ調査。'],
   ['SCREEN/SCRnnn.BMP', 'スクリーンショット。'],
 ], [42, 132]),
 ('p', '以前の版で SD の一番上に置かれていたファイルは、この版で最初に起動したときに自動でそれぞれのフォルダへ移ります。'),
 ('c', 'ファイル名について', 'ESP-IDF の FAT は短い名前（8.3 形式・大文字）で保存されます（例 20261212.CSV）。'),
 ('p', '書き込み後の自動復元。PC で焼き直すと Tab5 の中身（NVS）は消えますが、SD カードは消えません。起動時に、SD にある設定のうち本体に無いものだけを自動で補います。ログに restored wifi/ssid from SD などと出れば復元成功です（OTA 更新では設定は消えません）。'),
 ('p', '手動バックアップ・復元（SETUP）'),
 ('t', ['ボタン', '働き'], [
   ['BACKUP NOW', '今の設定をすぐ SD に保存（通常は自動なので不要）。'],
   ['RESTORE', 'SD の設定で全上書きし、反映のため自動で再起動します。'],
 ], [42, 132]),
 ('p', 'ブラウザの http://bluetti.local/sd でも記録のダウンロードができます。'),

 ('h', '13. 困ったとき'),
 ('t', ['症状', '対処'], [
   ['書き込めない', '3章（ブラウザ書き込み）の「対応ブラウザとうまくいかないとき」を見てください。'],
   ['号機が NEARBY に出てこない', 'ポータブル電源の電源を確認し近づけます。公式アプリと Tab5 は同時接続できません。公式アプリの Bluetooth 接続を解除し、アプリを完全に終了してください。'],
   ['号機は見えるのにつながらない（「BUSY?」と出る）', 'ほかの機器（純正の Display1 や公式アプリなど）が号機の Bluetooth を使っています。号機の画面に BT マークが出ていればこれです。号機の電源ボタンを長押しして入れ直すと、つながるようになります。'],
   ['REMAIN が 0 のまま', '数秒待つと本体の％が読めて表示されます。続くときは号機一覧で機種名と CAP を確認してください。'],
   ['タッチが効かない', '側面の電源ボタンで画面を消して点け直します。直らなければ電源を入れ直してください。'],
   ['画面が固まった', '数十秒で自動的に再起動します。直らなければ電源を入れ直してください。'],
   ['Siri が「接続できません」', 'iPhone のテザリングがオンか、ステータスバーに IP が出ているかを確認し、URL の bluetti.local をその IP に変えて試します。'],
   ['登録した号機を消したい', 'DEVICE の REGISTERED で DEL を2回押します。'],
 ], [46, 128]),

 ('h', '14. OTA で本体だけ更新する（Wi-Fi、PC なし）'),
 ('p', '一度書き込んだあとは、PC を使わずに Wi-Fi 経由で新しい版に更新できます（OTA）。登録号機・容量・待機電力・Wi-Fi などの設定はそのまま残ります。'),
 ('b', [
   'まず Wi-Fi につなぎます（11章）。ステータスバーに IP が出ていれば OK です。',
   'SETUP を押し、設定画面でもう一度 SETUP を押すと、FIRMWARE（ファームウェア）画面が開きます。',
   '現在の版（例 2026-12-15.232200）と、配信元のチャンネル（beta など）が表示されます。',
   'CHECK を押すと、新しい版があるか確認します。あれば「Update available」と出ます。',
   '新しい版があれば UPDATE NOW を押します。ダウンロード→書き込み→自動で再起動し、更新後の版で立ち上がります。',
 ]),
 ('c', '文鎮化しない仕組み', 'Tab5 の中にはアプリの保存場所が2つあり、更新は使っていない方に書き込みます。もし新しい版がうまく起動しなければ、自動的に前の版に戻ります。更新中は電源とWi-Fiを切らないでください。'),
 ('p', '更新後の最初の1回は、号機が一瞬つながりにくいことがありますが、数秒で自動的に復帰します。'),

 ('h', '15. CELL 画面（セル電圧）'),
 ('p', '電池はいくつかのセル（単電池）が直列につながっています。CELL 画面では、各セルの電圧をバーで並べて表示し、電池の状態（セル間のばらつき）を一目で確認できます。'),
 ('b', [
   '中段パネルをタップして CELL 表示にすると、「CELL >」ボタンが出ます。これを押すと CELL 画面が開きます。',
   '各セルの電圧（mV / V）をバーで表示します。高い・低いセルが色で分かります。',
   'パック全体の電圧（セルの合計）、最も高い／低いセルの番号も表示します。',
   '対応していない機種では値が出ないことがあります（セル情報を返さない機種）。',
 ]),

 ('h', '16. 充電・放電などの詳細設定（AORA 機種）'),
 ('p', 'AORA300・AORA10 などの対応機種では、CONFIG（設定）画面で充電・放電の詳細を本体から変更できます。対応していない機種ではこの画面は出ません。'),
 ('t', ['項目', '内容'], [
   ['充電上限（%）', '充電を止める残量の上限。電池を長持ちさせたいときに下げます。'],
   ['放電下限（%）', '放電を止める残量の下限。使い切りすぎを防ぎます。'],
   ['充電モード', '標準／静音／ターボ／カスタムを切り替えます。'],
   ['パワーリフティング', '定格を超える負荷に一時的に対応する機能のオン／オフ。'],
   ['画面消灯時間', 'ポータブル電源本体の画面が消えるまでの時間（30秒〜なし）。'],
   ['ECO（AC/DC）', '無負荷が続いたときに自動で出力を切る設定（オン／時間／しきい値 W）。'],
 ], [42, 132]),
 ('p', '▲ / ▼ や各ボタンで値を変えると、その場でポータブル電源へ反映されます。'),

 ('h', '17. 注意事項とクレジット'),
 ('b', [
   'このプログラムは非公式のものです。BLUETTI 社・M5Stack 社とは関係ありません。使用は自己責任でお願いします。',
   '電力量・残量・計算上の％は、数秒ごとの読み取りから計算した目安です。',
   'ポータブル電源は BLUETTI 公式アプリと Tab5 に同時接続できません。',
   '電池（NP-F550）の動作温度は 0〜40℃ です。夏の高温になる車内などに放置しないでください（発火・膨張のおそれ）。使わないときは電池を外して涼しい場所で保管してください。',
 ]),
 ('p', '寄付・サポート'),
 ('p', 'このプロジェクトが役に立った方からの寄付を受け付けています（任意）。日本国内の方は PayPay で送れます。PayPay アプリで「送る」→ 送金先の検索で PayPay ID「xcygnus7641」を入力して送金してください。使っていただくだけでも大歓迎です。お礼として、寄付してくださった方（金額は問いません）に、起動時の寄付画面をオフにする「寄付者コード」を、寄付の合計が3,000円以上の方に、Display Plus Home が使える「Homeコード」をお渡ししています。'),
 ('p', 'クレジット'),
 ('b', [
   '通信・暗号・レジスタの扱いは CoreS3 版からの移植です（元は nicpottier/bluetti-esp32-controller、MIT）。',
   '画面・タッチ・音・SD・RTC・電池は espp の M5Stack Tab5 BSP、BLE は NimBLE、Wi-Fi は esp-hosted / esp_wifi_remote。',
   'ブラウザ書き込みは ESP Web Tools（tasmota フォーク）、配布用 .exe は M5Stack の EasyLoader Packer（esptool 内蔵）で作成。',
   '画面フォント：Montserrat（SIL OFL）。本体のラベルは英語（LVGL の CJK フォント未搭載のため）。Web ページは日本語です。',
 ]),
]


# =========================================================================
#  ADVANCED GUIDE
# =========================================================================
ADVANCED = [
 ('h', '1. できること'),
 ('b', [
   'BLUETTI のポータブル電源に Bluetooth で直接つなぎます。スマホ・Wi-Fi・インターネットは不要です。',
   'AORA10・AORA30mini・AORA30 V2・AORA80・AORA100・AORA100mini・AORA100 V2・AORA200 V2（Elite 200 V2）・AORA300（Elite 300）・AC2A・AC50B・AC60・AC60P・AC70・AC200L・AC240・Apex 300・EB3A・Handsfree 1 / 2・Pioneer Na と走行充電器 Charger 1・Charger 2 に対応し（AC180 は未確認、FridgePower は非対応）、暗号化前の旧世代機にも自動で対応します。',
   '残量（%）、AC と DC の入力・出力（W）、残り電力量（Wh）を大きく表示します。',
   'AC 出力と DC 出力をタッチでオン／オフできます（DC のオフは誤操作防止のため5秒長押し）。',
   '最大 13台 まで同時接続します（C6 の標準版ファームで3台、8台版で8台、CoreS3 子機でさらに5台。18章）。',
   '充電／放電／待機の状態、本体が計算した「あと何時間」（LEFT／FULL）を表示します。',
   '直近1時間・満充電からの合計・電池側の電圧とWを、中段パネルのタップで切り替えます。',
   'セルごとの電圧をバーで並べる CELL 画面で、電池の状態（ばらつき）を確認できます。',
   'AORA 機種では、充電上限・放電下限・充電モード・パワーリフティング・画面消灯時間・ECO を本体から設定できます。',
   'ポータブル電源の本体ボタンやスマホで AC / DC を切り替えた場合も、数秒で画面に反映されます。',
   'Wi-Fi（iPhone のテザリングなど）につなぐと、Siri やスマホのブラウザからも操作できます（初期状態ではオフ）。',
   'Wi-Fi 経由で本体だけを更新できる OTA と、PC の Chrome だけで書き込めるブラウザ書き込みに対応します。',
   '画面上部を左右にスライドして明るさを調整できます。Tab5 本体の電池残量・充電状態・実測電流（mA）も上部に表示します。充電の ON/OFF は SETTINGS 画面のスイッチ（長押しで切替・既定オン）で行えます。',
   'microSD カードを挿すと、設定の自動バックアップと1分ごとの記録（CSV）、日・月・年の統計グラフができます。',
   'ボタン操作や操作不可のときに音が鳴ります（音量は設定で変更・消音できます）。',
   'Tapo のプラグや電球を Tab5 から直接操作でき、自動ルールの動作にも使えます。プラグの消費電力（W）と今日の電力量（kWh）を、ルールの条件にもできます（設定 → ネットワーク → TAPO）。',
   'Wi-Fi に「モバイルルーター」を登録できます。自動の順番は、自宅 → モバイルルーター → スマホです。',
   'タッチの反応を、触れる強さで決められます（設定 → 画面と音 → タッチの感度）。一覧のスクロールも滑らかになりました。',
   'Bluetooth スピーカーの音量を Tab5 で見て変えられます。自動で電源が切れるのを防ぐ設定も増えました。',
   'Display Plus Home：iPad やタブレットのブラウザで、全部の号機の残量・入出力、日・月・年のグラフ、セルの電圧を大画面で見て、AC・DC などを操作できます。CoreS3 に Display Plus Gate（試作）を書き込むと、外出先からも見られます（見るだけ）。寄付の合計が3,000円以上の方への、お礼の機能です（設定 → ネットワーク → Display Plus Home）。',
   'ログの自動送信：週に1回と、異常な再起動のあとに、ログを開発者（のんちゃん）の Discord へ送ります。はじめて使うときは同意とニックネームが必要です。以前から使っている方は「あとで」を選べて、参加しなくても今までどおり使えます。Wi-Fi の名前とパスワード、天気用の場所、録音した声は送りません。製造番号と Bluetooth のアドレスは、一部を伏せて送ります。',
   '1週間以上インターネットにつながっていないと、接続をお願いする案内が出ます。',
 ]),

 ('h', '2. 用意するもの'),
 ('t', ['もの', '説明'], [
   ['M5Stack Tab5', 'ESP32-P4 搭載・5インチ 1280×720。「Tab5 Kit（型番 K145）」は電池付属、本体のみの「Tab5（型番 C145）」は電池なし。'],
   ['電池（別売り）', 'NP-F550（2S リチウムイオン、7.4V / 2000mAh・14.8Wh、着脱式）。本体のみを買った場合は別途購入が必要。NP-F550 は一般的なカメラ用互換電池として入手できます。USB 給電だけでも動きます。'],
   ['USB-C ケーブル', 'データ通信対応のもの。'],
   ['PC（Windows / Linux）', 'ESP-IDF v5.4.5 が動く環境。初回にツール類をダウンロードします。'],
   ['BLUETTI ポータブル電源', '動作確認済み：AORA10・AORA30mini・AORA30 V2・AORA80・AORA100・AORA100mini・AORA100 V2・AORA200 V2（Elite 200 V2）・AORA300（Elite 300）・AC2A・AC50B・AC60・AC60P・AC70・AC200L・AC240・Apex 300・EB3A・Handsfree 1 / 2・Pioneer Na、走行充電器 Charger 1・Charger 2。AC180 はおそらく対応（未確認）。FridgePower は非対応。○△× の表は README を参照。'],
 ], [42, 132]),

 ('h', '3. 開発環境（ESP-IDF）'),
 ('p', 'ESP-IDF v5.4.5 を使います（ESP32-P4 と esp-hosted 対応版）。'),
 ('b', [
   'ESP-IDF v5.4.5 をインストールします（公式インストーラ、または git clone + install.ps1/.sh）。',
   'ESP-IDF ターミナル（export.ps1 / export.sh を読み込んだ状態）を開きます。',
   '対象チップを設定：idf.py set-target esp32p4',
 ]),
 ('c', '無線について', 'ESP32-P4 自体は無線を持たず、別チップ ESP32-C6 が esp-hosted(SDIO) 経由で BLE / Wi-Fi を担当します。依存コンポーネント（esp_hosted / esp_wifi_remote / NimBLE / espp BSP）は idf_component.yml で自動取得されます。set-target のあと、menuconfig の ESP-Hosted → Hosted SDIO Configuration で Tab5 の GPIO（CLK=12 CMD=13 D0=11 D1=10 D2=9 D3=8 slave RESET=15、4bit）を手で設定してください。'),

 ('h', '4. プログラムを開く'),
 ('b', ['リポジトリを取得：git clone https://github.com/xcygnus764/Bluetti-Tab5']),
 ('p', 'フォルダー構成は下表のとおりです。'),
 ('t', ['パス', '内容'], [
   ['main/main.cpp', '画面・タッチ・電力量・統計・設定・SD・音のメイン。CELL / CONFIG / FIRMWARE 画面もここ。'],
   ['main/bluetti_crypto.*', 'BLUETTI の V2 暗号ハンドシェイク。'],
   ['main/bluetti_ble.*', 'BLE 接続・Modbus レジスタ読み書き・V2 設定の読み書き。'],
   ['main/bluetti_ota.*', 'OTA（版の確認・ダウンロード・SD カードへ保存して updater で適用）。'],
   ['main/bluetti_web.*', 'Wi-Fi 時の HTTP サーバー・Siri API・QR。'],
   ['main/bluetti_sound.* / bluetti_backup.* / bluetti_wifi.*', '音／SD バックアップ／Wi-Fi・NTP。'],
   ['flash-tool.html / manifest-*.json / ota/', 'ブラウザ書き込みページと配信ファイル（15・16章）。'],
   ['updater/', 'factory スロットで動く小さなアップデーター（ブート選択・SD 更新・USB カードリーダー）。別プロジェクトで partitions.csv を共有。'],
   ['scripts/merge_bin.py / make_guides.py', '書き込み用1ファイルの生成／本ガイド PDF の生成。'],
   ['CMakeLists.txt / sdkconfig.defaults / partitions.csv', 'ビルド設定（partitions.csv は SDブート構成：factory updater ＋ ota_0 body の1スロット）。'],
 ], [56, 118]),

 ('h', '5. ビルドと書き込み'),
 ('b', [
   'ビルド：idf.py build',
   '書き込み＋ログ：idf.py -p COMxx flash monitor',
   'ビルドのたびに EasyLoader 用の1ファイル build/bluetti-tab5-merged.bin が自動生成されます。',
 ]),
 ('c', 'OTA を使うための sdkconfig（重要）', 'OTA の TLS 通信を ESP32-P4 で通すため、menuconfig で次の2つを設定します。(1) Component config → mbedTLS → Enable hardware AES acceleration をオフ（ソフトウェア AES）。(2) Component config → mbedTLS → Memory allocation strategy を External SPIRAM。BLE2接続＋LVGL で内部RAMが逼迫し、これが無いと証明書検証でメモリ確保に失敗して更新できません。あわせて Bootloader → App rollback をオンにします（sdkconfig.defaults に記録済み）。'),
 ('p', 'EasyLoader 用の .exe を作る（配布用）'),
 ('b', [
   'M5Stack の EasyLoader Packer を開きます。',
   'merged bin（build/bluetti-tab5-merged.bin）を指定し、チップを esp32p4、書き込みオフセットを 0x0 にします。',
   '生成した .exe をダブルクリック → Burn で、開発環境なしの PC でも書き込めます。',
 ]),
 ('c', '書き込みと設定', 'idf.py flash は NVS を消しませんが、EasyLoader の .exe は全消去します。SD カードに SETTINGS.BAK があれば起動時に自動復元されます（14章）。OTA 更新では NVS は消えず、設定は残ります。'),
 ('p', '自己テストとダッシュボードが出れば成功です。monitor に crypto init ok / dashboard built などが出ます。'),

 ('c', 'ビルドの種類・画面の言語・ログの送り先', 'main/build_flags.h の BLUETTI_RELEASE が 1 だとリリース版（release チャンネル）、0 だとベータ版です。画面の文字は英語で書き、日本語は scripts/lang/ja.py の対訳表から scripts/make_lang.py が main/ui_lang.h と日本語フォント（M PLUS 1p、使う字だけ）を作ります。Discord へのログ送信の宛先は main/secret_webhook.h（git に入れない）に書き、無ければ送信機能は出ません。'),
 ('h', '6. 初回起動と号機の登録'),
 ('c', '公式アプリとは同時につながりません', '公式アプリの Bluetooth・Wi-Fi 接続を解除し、アプリを完全に終了してから Tab5 を使ってください。'),
 ('b', [
   'ポータブル電源の電源を入れ、Tab5 の近くに置きます。',
   '未登録だと NEARBY が開くので、登録したい行をタップ（同時接続は最大10台）。',
   'DONE でメイン画面へ。PAIRING を経て接続されれば完了です。',
 ]),

 ('h', '7. メイン画面の見方'),
 ('p', '画面は横向き（1280×720）です。上から順に、ステータスバー・号機の見出し・6マスの情報・中段パネル・AC/DC/LED ボタン、左にサイドバーがあります。'),
 ('p', 'ステータスバー（最上段）'),
 ('t', ['表示', '意味'], [
   ['時刻・日付', '内蔵時計。Wi-Fi 接続時やブラウザを開いたときに自動で合います。'],
   ['WiFi x.x.x.x', 'Wi-Fi 接続中の IP アドレス。オフのときは出ません。'],
   ['BAT ○% CHG', 'Tab5 本体の電池残量。給電中は緑で CHG、残り少ないと橙。'],
   ['BLE ●●○○', '登録号機の接続状態（点の数＝接続中の台数）。'],
 ], [42, 132]),
 ('c', '明るさの調整', 'ステータスバーを左右にスライドすると画面の明るさが変わります（指を離すと保存）。周りが暗くなると、Tab5 のカメラで測った明るさに合わせて自動で暗い背景・暗めの明るさに切り替わります（区切りの値は「明るさの切り替え」画面で設定）。SETUP でも設定できます。'),
 ('p', '号機の見出し（2段目）'),
 ('b', [
   '「Unit N - 機種名」：表示中の号機の番号と機種。',
   '大きな ％：ポータブル電源の残量（本体表示と同じ値）。',
   '状態：CHARGING（充電中・緑）／ DISCHARGING（放電中・水色）／ IDLE（待機）。',
   '右上の時間：放電中は LEFT、充電中は FULL、待機は IDLE。24時間以上は「1d 5」＝1日5時間。先頭に ~ が付くときは本機の推定値です。',
 ]),
 ('p', '6マスの情報'),
 ('t', ['マス', '内容'], [
   ['REMAIN', '残り電力量（Wh）。'],
   ['AC IN / AC OUT', 'AC の入力 W ／ 出力 W。'],
   ['DC IN / DC OUT', 'DC の入力 W（ソーラー・車など）／ 出力 W。'],
   ['TEMP', '電池温度（対応機種のみ、℃）。'],
 ], [42, 132]),
 ('p', '中段パネル：タップで HOUR → TOTAL → CELL（9章）。CELL 表示の「CELL >」ボタンで CELL 画面（17章）。下段は AC / DC / LED、左サイドバーは号機切替・STATS・SETUP・LIGHT・DEVICE。'),

 ('h', '8. 操作一覧'),
 ('t', ['操作', '動作'], [
   ['AC をタップ', 'AC 出力のオン／オフ。本体が受け付けなかった場合は元に戻り音が鳴ります。'],
   ['DC をタップ（オフのとき）', 'DC 出力をオン。'],
   ['DC を5秒長押し（オンのとき）', 'DC 出力をオフ。カウントダウン中に離すと取り消し。'],
   ['サイドバー上部の号機タイル', '次の登録号機へ切替（空き番号は飛ばす）。全台つながったままなので待ち時間なし。'],
   ['号機タイルを長押し', '全台まとめ画面（ALL UNITS）。5台以上は横スワイプ、または右上の < > でページ切替。'],
   ['DEVICE ボタン', '号機一覧画面（10章）を開く。'],
   ['中段パネルをタップ', '電力量の表示モードを切り替え（HOUR → TOTAL → CELL）。'],
   ['ステータスバーを左右スライド', '画面の明るさを調整。'],
   ['SETUP をもう一度押す', '設定画面から FIRMWARE（OTA）画面へ（15章）。'],
 ], [52, 122]),
 ('p', 'AC / DC / LED ボタンは、そのとき表示している号機を操作します。照明のある機種は LIGHT ボタンが出て、押すたびに 消灯→クール→暖色→SOS と切り替わります。'),

 ('h', '9. 電力量の表示'),
 ('t', ['中段モード', '上段', '下段'], [
   ['HOUR', '1H IN：直近1時間の入力（Wh）', '1H OUT：直近1時間の出力（Wh）'],
   ['TOTAL', 'TOTAL IN：前回100%からの入力合計', 'TOTAL OUT：同じく出力合計'],
   ['CELL', 'CELL：電池の電圧（V）', 'CELL IN / OUT：電池側の W。差が変換ロス'],
 ], [26, 74, 74]),
 ('p', '計算は電池に出入りした W（電圧×電流、充放電は reg103 で判定）を台形積分。返さない機種は出力 W に待機電力（11章）を上乗せ。30秒を超えた間隔は数えません。TOTAL / REMAIN は5分ごとに本体へ保存します。100% で TOTAL は 0、REMAIN は定格容量にセットされます。'),

 ('h', '10. 号機一覧（DEVICE）画面'),
 ('p', 'サイドバーの DEVICE を押すと開きます。「登録済み（REGISTERED）」と「近くの機器（NEARBY）」があります。'),
 ('b', [
   'REGISTERED：登録済みの号機（スクロール）。右に接続中の側（Tab5 / CoreS3）。押すと号機の設定画面（定格容量・拡張容量・待機電力・LINK・RELINK・FORGET・CHARGE SETTINGS、11章）。',
   'NEARBY：見つかった BLUETTI。2段目は Bluetooth アドレスと電波強度（dBm）、CoreS3 子機があるときは聞こえている側（T5 / S3）。+ ADD で空き番号に登録。',
   'ADD: AUTO / TAB5 / CORES3（子機接続時のみ）：これから追加する号機の接続側。RESCAN：一覧を消して探し直し。',
   '下段：CORES3（子機の状態・書き込み画面）、AUTO: TAB5 FIRST / CORES3 FIRST（AUTO の号機をどちらに先につなぐか）。',
 ]),

 ('h', '11. 定格容量と待機電力の設定'),
 ('p', '定格容量（CAP）は REMAIN の計算に使う容量（Wh）です。対応機種の多くは機種名から自動で入ります（表は main.cpp の capFor）。表に無い機種は 0（AUTO）なので仕様を見て入力します。▲ / ▼ で桁を上下（5桁・1Wh 単位）、AUTO で 0（モデル標準値）に戻します。'),
 ('p', '待機電力（W）は、電池の電圧・電流を返さない機種で本体自身の消費を上乗せするための値です（標準 AC 10W / DC 5W）。拡張バッテリーをつないだ号機は EXP BATTERY に拡張分の Wh を入れると、残量と残り時間を「本体＋拡張」で計算します（初期値 0）。'),

 ('h', '12. 音と音量'),
 ('p', '操作に合わせて短い音が鳴ります。SETUP の BEEP VOLUME スライダーで音量を変更・消音できます（タップ音＝ボタン、確定音＝AC/DC/LED 切替、エラー音＝受け付けられなかったとき）。'),

 ('h', '13. Wi-Fi と Siri で操作する'),
 ('p', 'Wi-Fi（iPhone のテザリングなど）につなぐと、スマホのブラウザや Siri から操作できます（初期状態はオフ）。SETUP または DEVICE → WIFI から SSID とパスワードを入力して接続すると、ステータスバーに IP が出ます。切れても戻れば自動再接続します。'),
 ('p', '同じ Wi-Fi で http://bluetti.local/ を開くと操作ページと各リンク（/settings・/stats・/sd・/shortcuts）が使えます。Siri は /shortcuts の「電源 を追加」か、SETUP 画面の QR から追加します。'),
 ('t', ['話す言葉', '動作'], [
   ['「1号機」など番号 / 次の号機', '表示する号機を切り替え。'],
   ['残量は', '残量・残り Wh・AC/DC の状態を読み上げ。'],
   ['AC オン／オフ、DC オン／オフ', '表示中の号機の AC / DC を切り替え。'],
   ['明るさ0〜明るさ10', '外部照明の明るさ（Grove - MOSFET 接続時のみ）。'],
 ], [46, 128]),
 ('c', '命令の URL', 'http://bluetti.local/api/voice?text=… で話した言葉で操作。/api/ac?on=1、/api/dc?on=0&confirm=1、/api/next、/api/show?st=2、/api/say、/api/status も使えます。末尾に &st=2 を付けるとその号機を操作します。'),
 ('p', 'USB の Bluetooth ドングル（Realtek 系、エレコム LBT-UAN06C2 で確認）を USB-A に挿すと、クラシック Bluetooth を Tab5 自身のスタックで扱います。1つのドングルで iPhone とスピーカーに同時につなぎます。'),
 ('t', ['機能', '仕組みと主なファイル'], [
   ['サイレントSiri', 'HFP でつないで Siri を呼び、SCO で「インターネット共有をオン／オフにして」を送ります（bt_pan.h・bt_hfp.h・bt_sco.h・bluetti_dongle.cpp）。'],
   ['ボイスSiri', 'CarPlay 中などで iPhone が SCO を断ったとき、A2DP（SBC）でスピーカーへ「ヘイSiri」の録音と機械の声を続けて流します（bt_a2dp.h・bluetti_carvoice.cpp、判断は car_logic.h）。録音は SD の VOICE/CAR1.PCM（48 kHz・16 bit・モノラル）。'],
   ['スピーカーを眠らせない', '接続を保ち、4分ごとに無音を再生します（4秒か0.5秒。ほかに「接続だけ」「低い音」）。声の前にも3秒（音声案内は1.5秒）流して、頭が切れるのを防ぎます。'],
 ], [42, 132]),

 ('p', 'Display Plus Home（/home）：Homeコードを入れた Tab5 だけが返す大画面のページです。グラフは SD の1分ごとの記録（/api/csv）と、1日1行のまとめ DATA/DAYSUM.CSV（/api/sums、初めて開いたときに過去の分を作成）から描きます。セルは /api/cellinfo で、画面を開いている間だけ読みます。'),
 ('p', 'Display Plus Gate（CoreS3、ota/cores3-gate/・試作）：MicroLink で利用者自身の Tailscale に参加し、Home の読み取りの通信だけを Tab5 へ中継します。操作・設定の通信は通しません。Wi-Fi は、書き込み時に USB で渡した鍵で暗号化し、Tab5 の Bluetooth の広告で知らせます（接続枠は使いません）。ページはブラウザに保存され、Tab5 と直接つながるときは直接、だめなら Gate 経由に自動で切り替わります。'),
 ('h', '14. SD カード（自動バックアップと記録）'),
 ('p', 'microSD カード（32GB 以下・FAT32）を挿すと、設定と電力量を自動保存し、1分ごとの記録も残します。'),
 ('t', ['ファイル', '中身'], [
   ['SETTINGS.BAK', '登録号機・定格容量・待機電力・Wi-Fi・表示設定。変更の約20秒後と5分ごとに保存。'],
   ['DATA/年/月/YYYYMMDD.CSV', '1分ごと：時刻・号機・残量・AC/DC 入出力 W・残り Wh・電池電圧/電流・温度など。'],
   ['LOGS/BOOT.TXT ほか', '起動時の書き込みテストと再起動の履歴、操作の履歴、通信の記録、レジスタ調査。'],
   ['SCREEN/SCRnnn.BMP', 'スクリーンショット（24bit BMP）。'],
 ], [42, 132]),
 ('p', 'フォルダは起動時に作られ、旧版で SD 直下にあったファイル（*.CSV・BOOT.TXT・SCR*.BMP など）は自動でそれぞれのフォルダへ移します（main/bluetti_sdpath.h）。'),
 ('p', 'EasyLoader の .exe は NVS を全消去しますが SD は消えません。起動時、本体に無い設定だけ SD から補います（restored … のログ）。SETUP の BACKUP NOW / RESTORE で手動保存・復元、http://bluetti.local/sd で記録のダウンロードもできます。'),

 ('p', 'スクリーンショット：ステータスバーに指を置いて動かさずに押し続けると、画面を SD の SCREEN/SCRnnn.BMP（24bit、約2.7MB）に保存します。LVGL の Snapshot（CONFIG_LV_USE_SNAPSHOT=y）が必要で、画面は PSRAM の一時バッファに描き直してから別タスクで書き込みます。http://bluetti.local/sd で表示できます。'),
 ('h', '15. OTA（ファームウェアの配信と更新）'),
 ('p', 'OTA は GitHub 上の版情報を本体が確認し、新しければダウンロードする仕組みです。本体側の操作は「かんたんガイド」8章と同じ（SETUP をもう一度 → FIRMWARE → CHECK → UPDATE NOW）です。'),
 ('p', '仕組み（SDブート）'),
 ('b', [
   'アプリ領域は1つ（partitions.csv の ota_0 = body）だけで、第2スロットはありません。そのため OTA は動作中の自分自身を上書きできません。UPDATE NOW は新しい版をダウンロードして /sdcard/DP/BODY.BIN に保存し、同じフォルダに AUTO という目印を置いてから otadata を消して再起動します。',
   '再起動すると、otadata が無効なのでブートローダは factory スロット（アップデーター）を起動します。アップデーターは AUTO を見つけると BODY.BIN を自動で ota_0 に書き込んで検証し、新しい版を起動します（SD 更新の経路を再利用）。手で置いた BODY.BIN（AUTO 無し）は、アップデーターの UPDATE FROM SD ボタンで適用します。',
   '版は「日付.時刻」（例 2027-01-01.194247、ビルド時に自動生成）。配信元は beta / release の2チャンネルで、本体のビルドに FW_CHANNEL（bluetti_ota.cpp、build_flags.h の BLUETTI_RELEASE）として埋め込まれます。',
   'CHECK は ota/<channel>/latest.txt を読み、現在より新しいときだけ更新を提案します。beta は builds/<版>.bin を直接取得（キャッシュ回避）、release は bluetti-tab5.bin を取得します。',
 ]),
 ('p', '新しい版を配信する手順'),
 ('b', [
   'build_flags.h の BLUETTI_RELEASE を配信先に合わせる（0=beta / 1=release）。版はビルドごとに自動で付きます。',
   'idf.py build でビルドし、build/bluetti-tab5.bin を取り出す。',
   'python scripts/ota_publish.py --channel <channel> --version <版> --bin build/bluetti-tab5.bin で ota/<channel>/ に置き（beta は builds/ と versions.txt を最新3件に自動整理）、コミット・プッシュする。',
   '本体で CHECK → UPDATE NOW。更新後に up-to-date になれば配信成功です。',
 ]),
 ('c', '検証版（beta）と公開版（release）', 'beta / release とも flash-tool.html の中で、チャンネル選択（beta は合言葉で解除）で切り替えます。release には必ず FW_CHANNEL="release"（BLUETTI_RELEASE=1）でビルドしたファームを置いてください。なお SDブートへの移行はパーティションテーブルごと変わるため OTA ではできません（旧レイアウトからは必ず USB で書き込みます。16章）。'),

 ('h', '16. ブラウザで書き込む（flash-tool.html）'),
 ('p', 'PC の Chrome / Edge から、USB 接続で Tab5 に書き込めます（開発環境・EasyLoader 不要）。flash-tool.html は esptool-js を使い、ポート選択は最初の1回だけ・以降は自動、書き込み後はそのままシリアルログを表示します。チャンネル（release / beta / CoreS3）も1ページで切り替えます。'),
 ('t', ['ファイル', '役割'], [
   ['flash-tool.html', '統合書き込みページ。release は合言葉なし、beta は合言葉で解除。ポート自動選択・ログ保存つき。'],
   ['manifest-release.json / manifest-beta.json', '焼く5ファイルとオフセットの定義（SDブート構成）。new_install_prompt_erase は false（設定を残す）。'],
   ['ota/<channel>/*.bin', 'bootloader@0x2000 / partition-table@0x8000 / ota_data_initial@0xf000 / dp-updater（factory）@0x20000 / body（ota_0）@0x1a0000。'],
 ], [56, 118]),
 ('b', [
   'GitHub Pages を有効化：リポジトリ Settings → Pages → Deploy from a branch → main / root。.nojekyll を置き .bin をそのまま配信します。',
   '書き込みページ：https://xcygnus764.github.io/Bluetti-Tab5/flash-tool.html',
   'ページを Chrome / Edge で開き、チャンネルを選び（beta は合言葉で解除）、「接続して書き込む」→ Tab5 のポートを選ぶ（初回だけ）。nvs とウェイクモデル領域（0xF00000）は書き込み対象外なので、登録号機・Wi-Fi などの設定は残ります（アイリスは保存位置が変わるため再設定が必要）。',
 ]),
 ('c', 'チャンネルと公開版ビルド', 'release チャンネルには必ず FW_CHANNEL="release"（BLUETTI_RELEASE=1）でビルドしたファームを置いてください（beta と同じ .bin を置くと、一般ユーザーが beta の OTA を受けてしまいます）。bootloader / partition-table / ota_data_initial / dp-updater（アップデーター）の4ファイルはチャンネル共通です。'),
 ('c', '初回書き込み用の固定ファイルの更新', 'bootloader.bin / partition-table.bin / ota_data_initial.bin / dp-updater.bin は、partitions.csv・ブートローダ・アップデーター（updater/）を変えたときだけ再生成して差し替えます。body（bluetti-tab5.bin）は ota_publish.py で更新されます。アップデーター本体は updater/ を idf.py build してできる updater/build/dp-updater.bin です。'),

 ('h', '17. 充電・放電などの詳細設定（AORA）／ CELL 画面'),
 ('p', 'CONFIG（設定）画面（AORA300・AORA10 など対応機種のみ）で、充電・放電の詳細を本体から変更できます。'),
 ('t', ['項目', '内容（対応レジスタ）'], [
   ['充電上限 / 放電下限（%）', '充電を止める上限 / 放電を止める下限（R2023 / R2022）。'],
   ['充電モード', '標準／静音／ターボ／カスタム（R2020）。'],
   ['パワーリフティング', '定格超の負荷に一時対応する機能のオン／オフ（R2021）。'],
   ['画面消灯時間', '本体画面が消えるまでの時間、30秒〜なし（R2067）。'],
   ['ECO（AC/DC）', '無負荷が続くと自動で出力オフ。オン／時間／しきい値 W（R2014〜R2019）。'],
 ], [50, 124]),
 ('p', 'CELL 画面は、中段パネルを CELL 表示にして出る「CELL >」ボタンから開きます。各セルの電圧をバーで並べ、パック電圧（セルの合計）と最も高い／低いセルを表示します。セル情報を返さない機種では値が出ません。拡張バッテリーをつないだ号機では上部に「PACK 1 / 2 / 3」ボタンが出て、タップすると内蔵・拡張それぞれのセルと型番（B300K など）に切り替わります（切替に約10秒）。'),

 ('h', '18. 台数を増やす（C6 の8台版・CoreS3 子機）'),
 ('p', 'Tab5 の Bluetooth は内蔵の ESP32-C6 が受け持ちます。標準版ファームの同時接続は3台です。'),
 ('t', ['構成', '台数', '方法'], [
   ['C6 標準版', '3', '純正のまま、または C6 RADIO 画面の「標準版 (3)」（2.13.31、ota/c6/std.txt）。'],
   ['C6 8台版', '8', 'SETUP → FIRMWARE → C6 RADIO → CHECK → 「8台版 (8)」。esp-hosted 2.13 系の slave、BLE 8リンク（2.13.84、ota/c6/latest.txt）。書き込み後に Tab5 が再起動します。標準版にはいつでも戻せます。'],
   ['＋ CoreS3 子機', '＋5', 'CoreS3 を Tab5 の USB-A へ。DEVICE → CORES3 →「v3 を書く」で子機ファームを書き込み（PC 不要）。号機番号は Tab5 側で 0〜7 の通信路に割り当てます。'],
 ], [36, 14, 124]),
 ('b', [
   '号機ごとの接続側は LINK（AUTO / TAB5 / CORES3）で選べます。AUTO は DEVICE 画面下の TAB5 FIRST / CORES3 FIRST の順。',
   'C6 の書き換えで MAC アドレスなど個体の情報は消えません。書き換えに失敗しても、USB ダウンローダーで書き直せます（c6-tool.html で吸い出し・書き戻し）。',
   'Tab5 側の接続が返事をしないまま止まったときは、15秒で取りやめ、20秒でやり直します（接続ログに記録）。',
 ]),

 ('h', '19. 困ったとき'),
 ('t', ['症状', '対処'], [
   ['書き込めない', '5章「ビルドと書き込み」を見てください。'],
   ['OTA が通らない（証明書エラー等）', '5章の sdkconfig（ソフト AES ＋ External SPIRAM）を確認してください。内部RAM不足が原因です。'],
   ['号機が NEARBY に出てこない', '公式アプリの Bluetooth 接続を解除し、アプリを完全に終了してください。'],
   ['号機は見えるのにつながらない（「BUSY?」と出る）', 'ほかの機器（純正の Display1 や公式アプリなど）が号機の Bluetooth を使っています。号機の画面に BT マークが出ていればこれです。号機の電源ボタンを長押しして入れ直すと、つながるようになります。'],
   ['REMAIN が 0 のまま', '数秒待つと本体の％が読めます。続くときは機種名と CAP を確認してください。'],
   ['タッチが効かない / 画面が固まった', '側面の電源ボタンで消して点け直す。数十秒で自動再起動することもあります。'],
   ['Siri が「接続できません」', 'テザリングと IP を確認し、bluetti.local をその IP に変えて試します。'],
   ['4台目以降がつながらない', 'ステータスバーの「B ○/8」で C6 が8台版かを確認（18章）。接続ログ http://bluetti.local/connlog で原因を見ます。'],
   ['CoreS3 子機が見つからない', 'CoreS3 のリセットを緑の LED まで約3秒長押しして、もう一度「v3 を書く」。'],
 ], [50, 124]),

 ('h', '20. 注意事項とクレジット'),
 ('b', [
   'このプログラムは非公式のものです。BLUETTI 社・M5Stack 社とは関係ありません。使用は自己責任でお願いします。',
   '電力量・残量・計算上の％は、数秒ごとの読み取りから計算した目安です。',
   'ポータブル電源は BLUETTI 公式アプリと Tab5 に同時接続できません。',
   '電池（NP-F550）の動作温度は 0〜40℃ です。夏の高温になる車内などに放置しないでください（発火・膨張のおそれ）。使わないときは電池を外して涼しい場所で保管してください。',
 ]),
 ('p', '寄付・サポート'),
 ('p', 'このプロジェクトが役に立った方からの寄付を受け付けています（任意）。日本国内の方は PayPay で送れます。PayPay アプリで「送る」→ 送金先の検索で PayPay ID「xcygnus7641」を入力して送金してください。お礼として、寄付してくださった方（金額は問いません）に、起動時の寄付画面をオフにする「寄付者コード」を、寄付の合計が3,000円以上の方に、Display Plus Home が使える「Homeコード」をお渡ししています。'),
 ('p', 'クレジット'),
 ('b', [
   '通信・暗号・レジスタの扱いは CoreS3 版からの移植です（元は nicpottier/bluetti-esp32-controller、MIT）。',
   '画面・タッチ・音・SD・RTC・電池は espp の M5Stack Tab5 BSP、BLE は NimBLE、Wi-Fi は esp-hosted / esp_wifi_remote、OTA は esp_http_client（ダウンロード）＋ esp_ota（アップデーターでの書き込み）。アップデーターの USB カードリーダーは espp UsbDevice（TinyUSB MSC）。',
   'ブラウザ書き込みは esptool-js（flash-tool.html）、配布用 .exe は M5Stack の EasyLoader Packer（esptool 内蔵）で作成。',
   '画面フォント：Montserrat、M PLUS 1p（どちらも SIL OFL）。',
 ]),
]



# =========================================================================
#  LOG GUIDE
# =========================================================================
LOG = [
 ('h', '1. このガイドでできること'),
 ('b', [
   'ポータブル電源が持っている内部の値（レジスタ）をまとめて読み取り、ファイルに保存します。まだ対応していない機種で、残量や出力がどの番地に入っているかを調べるために使います。',
   'AC / DC / ライトを、いつ・どこから操作したかの履歴を残します。',
   'Tab5 が再起動したとき、その時刻と理由を残します。',
   '残量や入出力の値を1分ごとに残します。',
   '温度の候補レジスタを常時サンプリングして記録します（インバーター温度と電池温度の切り分け調査用）。',
   'どのファイルも、スマホのブラウザーか SD カードから取り出せます。',
 ]),

 ('h', '2. 用意するもの'),
 ('t', ['もの', '説明'], [
   ['microSD カード', '32GB 以下・FAT32。記録はすべてここに保存されます。カードがないと記録できません。'],
   ['スマホまたは PC', 'ブラウザーでファイルを取り出すとき（Wi-Fi 接続時）。SD カードを抜いて PC で読む方法でも構いません。'],
   ['ポータブル電源', '調べたい機種。Tab5 に登録して、接続されている状態にします。'],
 ], [42, 132]),
 ('c', '公式アプリは終了しておく', 'ポータブル電源は BLUETTI 公式アプリと Tab5 に同時接続できません。調査の間は、公式アプリの Bluetooth 接続を解除してアプリを終了してください。'),

 ('h', '3. 記録されるファイルの一覧'),
 ('t', ['ファイル', '中身', '書き込まれるとき'], [
   ['LOGS/REGDUMP1.TXT', 'レジスタ調査の結果。数字は号機番号（2号機なら REGDUMP2.TXT）。', 'REG DUMP を実行したとき'],
   ['DATA/TEMPLOG1.CSV', '温度の候補レジスタの値（インバーター温度を除外するための調査用）。', '温度サンプリング中、一定間隔'],
   ['LOGS/EVENTS.TXT', 'AC / DC / ライトの操作、号機の接続・切断、Wi-Fi のつながり方（つながった／切れた理由。ネットワーク名は残しません）、異常な再起動の直前に何をしていたか（blackbox の行）。', '操作や変化があるたび'],
   ['LOGS/BOOT.TXT', 'Tab5 が起動した時刻と、再起動の理由。', '起動するたび'],
   ['DATA/2026/12/20261215.CSV など', '1分ごとの残量・入出力 W・電池の電圧と電流・温度・残り Wh。日付ごとに1ファイル、年と月のフォルダに分けて保存。', '接続中、1分ごと'],
 ], [36, 86, 52]),
 ('p', 'ファイル名は SD カード上では大文字になります。'),
 ('c', 'つながらない機種の調査（接続ログ）', '号機が接続できないときは、SD に記録が残りません。そのときは Tab5 と同じ Wi-Fi のスマホで http://bluetti.local/connlog を開くと、接続のどこで止まったか（サービス発見・購読・暗号ハンドシェイクなど）が文字で見られます。画面を保存して送ってください。'),

 ('h', '4. レジスタ調査（REG DUMP）の取り方'),
 ('p', 'ポータブル電源のレジスタ 0〜7999 を順に読み、応答のあった値をファイルに保存します。読み取り専用で、ポータブル電源の設定を書き換えることはありません。'),
 ('p', '本体で始める'),
 ('b', [
   'SD カードを挿し、調べたい号機が接続されていることを確認します。',
   '左のサイドバーの DEVICE を押し、調べたい号機の行をタップします。',
   '号機の設定画面で DUMP（短い調査）か WIDE（全範囲）を押します。',
   'ボタンの表示が「STOP 12%」のように変わり、数字が進みます。数分かかります。',
   '「DUMP DONE」になったら完了です。',
 ]),
 ('p', 'ブラウザーで始める'),
 ('b', [
   'Tab5 と同じ Wi-Fi につないだスマホで http://bluetti.local/sd を開きます。',
   '下のほうの「レジスタ調査（他機種の対応用）」にある「表示中の号機で調査を始める」を押します。',
   '進み具合はページを再読み込みすると更新されます。「中止する」で止められます。',
 ]),
 ('t', ['表示', '意味'], [
   ['REG DUMP', '待機中。押すと開始します。'],
   ['STOP 12%', '調査中（数字は進み具合）。押すと中止します。'],
   ['DUMP DONE', '完了。ファイルができています。'],
   ['DUMP STOPPED', '中止した、または途中で接続が切れた。途中までのファイルは残ります。'],
   ['NO SD CARD', 'SD カードに書き込めなかった。'],
 ], [42, 132]),
 ('c', '調査中の注意', '調査が終わるまで、AC / DC などのボタンには触れないでください。調査している間は、ほかの号機の表示が更新されません（終われば元に戻ります）。押したときにエラー音が鳴る場合は、SD カードが入っていないか、その号機が接続されていません。'),
 ('p', 'ファイルの中身：1行が1かたまりで、「R」のあとが最初のレジスタ番号、続く数字がその番号から順に並んだ値（10進数）です。例：R100: 5234 12 98 2 0 300 … は、レジスタ100が5234、101が12、102が98、という意味です。'),

 ('h', '5. 操作の前後を比べる取り方'),
 ('p', 'ある操作でどのレジスタが変わるかを調べるには、操作の前と後で1回ずつ調査を取り、2つのファイルを比べます。'),
 ('b', [
   '操作の前の状態で REG DUMP を取り、ダウンロードして名前を変えておきます（例：AC-OFF.TXT）。',
   '操作をします（例：AC をオンにして、機器をつなぐ）。',
   'もう一度 REG DUMP を取り、同じようにダウンロードして名前を変えます（例：AC-ON.TXT）。',
   '両方のファイルを送ります。',
 ]),
 ('c', '上書きに注意', '同じ号機で取り直すと、REGDUMP のファイルは上書きされます。1回取るごとにダウンロードするか、SD カードから別の名前でコピーしてください。'),
 ('p', '調べると役に立つ組み合わせの例：AC オフ／オン、DC オフ／オン、充電中／充電していないとき、残量が大きく違うとき（例：100% と 50%）、内蔵ライトの消灯／点灯。'),

 ('h', '6. 温度サンプリング（TEMPLOG）'),
 ('p', 'AC200L などで、どのレジスタが電池温度でどれがインバーター温度かを切り分けるため、温度の候補レジスタを常時サンプリングして TEMPLOGn.TXT に記録します（インバーター温度を除外するための調査用）。'),
 ('b', [
   '調べたい号機を接続した状態で、温度サンプリングを開始します（本体の該当操作、またはブラウザーの /sd ページから）。',
   '一定間隔で候補レジスタの値が記録されます。AC のオン・オフや高温・低温の状態を変えながら取ると、どの値がどの温度かを比べられます。',
   '取れたファイルを、そのときの状態（AC オン／オフ、室温、体感の熱さなど）と一緒に送ってください。',
 ]),

 ('h', '7. 操作の履歴（EVENTS.TXT）'),
 ('p', 'いつ・どの号機を・どこから操作したかが、1行ずつ残ります。'),
 ('t', ['行の例', '意味'], [
   ['No.1 connected AORA300 AC ON DC OFF', '1号機が接続された。そのときの AC / DC の状態。'],
   ['No.1 AC OFF request (screen)', 'Tab5 から AC オフを指示した。かっこ内は操作元。'],
   ['No.1 AC is OFF', 'ポータブル電源が実際に AC オフになった。'],
   ['No.1 DC is ON (station)', 'Tab5 から操作していないのに DC がオンになった。'],
   ['EXT LIGHT 5 (Siri)', '外部照明の明るさを5にした。'],
   ['No.2 disconnected', '2号機の接続が切れた。'],
 ], [66, 108]),
 ('p', '操作元：screen＝Tab5 の画面、web＝ブラウザー、Siri＝Siri のショートカット、station＝ポータブル電源本体のボタンや公式アプリなど Tab5 以外での変化。request の行のあとに is ON / is OFF が続かない場合は、その操作が効かなかったことを示します。'),

 ('h', '8. 再起動の履歴（BOOT.TXT）'),
 ('p', 'Tab5 が起動するたびに、時刻と理由が1行追加されます。勝手に再起動する不具合の調査に使います。'),
 ('t', ['理由（reason=）', '意味'], [
   ['POWERON', '電源が入った、または電源が一度完全に切れた。'],
   ['BROWNOUT', '電源の電圧が一瞬下がった。'],
   ['PANIC', 'プログラムの異常で止まった。'],
   ['INT_WDT / TASK_WDT / WDT', 'プログラムが固まり、自動で再起動した。'],
   ['SW', '設定の復元や OTA 更新など、プログラムが自分で再起動した。'],
   ['EXT / USB', 'リセットボタンや USB からのリセット。'],
   ['other', '上記以外。code= の数字で区別します。'],
 ], [56, 118]),

 ('h', '9. 1分ごとの記録（CSV）'),
 ('p', '接続中の号機ごとに、1分に1行が残ります。日付ごとに DATA/2026/12/20261215.CSV のようなファイルになり、Excel で開けます。'),
 ('t', ['列', '中身'], [
   ['time / unit / model', '時刻、号機番号、機種名'],
   ['soc', '残量（％）'],
   ['ac_in / dc_in / ac_out / dc_out', 'AC・DC の入力と出力（W）'],
   ['pack_v / pack_a', '電池の電圧（V）と電流（A）'],
   ['temp_c / rem_wh', '電池温度（℃）、残り電力量（Wh）'],
 ], [56, 118]),

 ('h', '10. ファイルの取り出し方'),
 ('p', 'ブラウザーで取り出す（Wi-Fi 接続時）'),
 ('b', [
   'Tab5 と同じ Wi-Fi につないだスマホか PC で http://bluetti.local/sd を開きます。',
   'ファイルの一覧が出ます。REGDUMP・TEMPLOG・CSV はタップすると保存されます。',
   'BOOT.TXT と EVENTS.TXT はタップするとその場で開きます。内容をコピーするか、画面を保存して送ってください。',
 ]),
 ('c', 'bluetti.local が開かないとき', 'Tab5 の画面上部に出ている IP アドレス（例 172.20.10.3）を使い、http://172.20.10.3/sd のように開いてください。'),
 ('p', 'SD カードから取り出す：Tab5 の電源を切ってから SD カードを抜き、PC のカードリーダーで必要なファイルをコピーして、カードを戻して電源を入れます。'),
 ('p', 'USB カードリーダーで取り出す（SD を抜かずに）：Tab5 を USB-C で PC につなぎ、アップデーター画面の USB CARD READER を使うと、SD カードが PC のドライブとして見えます。必要なファイルをコピーしたら EXIT で戻します。アップデーター画面は、電源を入れた直後の15秒以内、または本体の SETUP → … → START UPDATER から入れます。'),

 ('h', '11. 送るときに添えてほしいこと'),
 ('b', [
   'ポータブル電源の機種名（本体の表記どおり）と、Tab5 の画面に出ている機種名。',
   'ファイルを取ったときの状態（AC / DC のオン・オフ、充電中かどうか、残量、つないでいた機器）。',
   '不具合の場合は、起きた時刻と、その直前に何をしたか。',
   'ポータブル電源本体やアプリに表示されていた値（残量％、入出力 W など）。番地を特定する手がかりになります。',
 ]),

 ('h', '12. 困ったとき'),
 ('t', ['症状', '対処'], [
   ['REG DUMP を押すとエラー音が鳴る', 'SD カードが入っているか、その号機が接続されているかを確認します。'],
   ['NO SD CARD と出る', 'SD カードを挿し直します。32GB 以下・FAT32 のカードを使ってください。'],
   ['DUMP STOPPED になる', '途中で接続が切れています。ポータブル電源を近づけ、公式アプリが接続していないか確認して取り直します。'],
   ['一覧にファイルが出ない', '調査が DUMP DONE になってから、/sd のページを開き直します。'],
   ['時刻が「no clock」になる', 'Tab5 の時計が合っていません。Wi-Fi につなぐか、ブラウザーで bluetti.local を開くと自動で合います。'],
 ], [52, 122]),

 ('h', '13. 注意事項'),
 ('b', [
   'レジスタ調査は読み取り専用です。ポータブル電源の設定は変更しません。',
   'SD カードの SETTINGS.BAK は送らないでください。Wi-Fi のパスワードなどの設定が入っています（ブラウザーの一覧にも表示されません）。',
   'REGDUMP・TEMPLOG・EVENTS・BOOT・CSV の各ファイルに、Wi-Fi のパスワードは含まれません。',
   'このプログラムは非公式のものです。BLUETTI 社・M5Stack 社とは関係ありません。使用は自己責任でお願いします。',
 ]),
 ('p', '寄付・サポート：日本国内の方は PayPay で送れます。PayPay アプリで「送る」→ 送金先の検索で PayPay ID「xcygnus7641」を入力して送金してください。'),
]


def main():
    # The easy guide (with screen pictures) is built by make_easy_visual.py.
    import make_easy_visual
    make_easy_visual.main()
    import make_voice_guide
    make_voice_guide.main()  # voice guide (with pictures)
    import make_settings_guide
    make_settings_guide.main()
    build_guide(
        os.path.join(ROOT, 'BLUETTI-Tab5-log-guide.pdf'),
        'ログの取り方ガイド', 'ログの取り方ガイド',
        'レジスタ調査や操作・再起動の履歴など、調査用の記録（ログ）の取り方と送り方の手順書です。',
        [('p', '不具合の調査や未対応機種の対応に協力いただくための、記録（ログ）の取り方をまとめています。')],
        FW_LINE_VER + ' ／ 非公式ツールです。BLUETTI 社・M5Stack 社とは関係ありません。',
        LOG)
    build_guide(
        os.path.join(ROOT, 'BLUETTI-Tab5-advanced-guide.pdf'),
        '上級者向けガイド', '上級者向けガイド',
        '開発環境（ESP-IDF v5.4.5）でビルドして書き込み、プログラムを自分で変更したい方向けの手順書です。',
        [('p', '書き込むだけなら「かんたんガイド」（BLUETTI-Tab5-easy-guide.pdf）の方が簡単です。')],
        FW_LINE_VER + ' / ESP-IDF v5.4.5 ／ 動作確認：M5Stack Tab5、Windows 11、対応機種は README の表。非公式ツールです。',
        ADVANCED)


if __name__ == '__main__':
    main()
