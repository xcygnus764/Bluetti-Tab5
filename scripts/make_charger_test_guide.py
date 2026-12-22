# -*- coding: utf-8 -*-
"""
Tester's guide for BLUETTI Charger 1 / Charger 2 on Display Plus (Tab5).

For first-time testers: what to install, how to register the charger, what to
compare with the BLUETTI app, how to pick A / B on the Charger 1 TYPE screen,
and which files to send back. Screens are drawn with make_easy_visual.Screen.

    python scripts/make_charger_test_guide.py [out.pdf]
"""
import os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import make_guides as G
import make_easy_visual as V
from reportlab.lib.units import mm
from reportlab.platypus import Spacer, Paragraph, Table, TableStyle, CondPageBreak

FW = '検証版（ベータ）2026-12-19 以降'
CYAN, SKY, LIGHT, DIM, GREEN, AMBER = V.CYAN, V.SKY, V.LIGHT, V.DIM, V.GREEN, V.AMBER
PURPLE, RED, TILE, TILE_BD = '#c58cff', '#ff6b6b', V.TILE, V.TILE_BD


def box(sc, x, y, w, h, col, title, big, sub):
    sc.rect(x, y, w, h, TILE, col, sw=2)
    sc.text(x + 16, y + 10, title, 26, col)
    sc.text(x + w - 16, y + 50, big, 46, LIGHT, 'end')
    sc.text(x + w - 16, y + h - 34, sub, 20, DIM, 'end')


def arrow(sc, x, y, col, left=False):
    sc.text(x, y, '<<' if left else '>>', 30, col)


def charger2():
    sc = V.Screen()
    sc.status('B 2/8   S 0/5')
    sc.sidebar(3)
    sc.text(228, 71, 'Unit 3  Charger 2', 48, LIGHT)
    sc.text(1268, 84, 'STATION 64%', 28, GREEN, 'end')
    box(sc, 228, 134, 320, 150, AMBER, 'SOLAR', '420 W', '38.2 V  11.00 A')
    box(sc, 228, 300, 320, 150, AMBER, 'CAR BATTERY', '+330 W', '13.8 V  23.90 A')
    sc.rect(618, 200, 250, 184, '#082630', CYAN, sw=3)
    sc.text(743, 240, 'CHARGER', 28, CYAN, 'middle')
    sc.text(743, 296, 'set 29.2 V', 20, DIM, 'middle')
    sc.text(743, 326, 'max 800 W', 20, DIM, 'middle')
    box(sc, 940, 134, 337, 150, GREEN, 'TO STATION', '542 W', '25.6 V  21.17 A')
    box(sc, 940, 300, 337, 150, PURPLE, 'BATTERY PORT', '+200 W', '25.9 V  charging')
    arrow(sc, 562, 214, AMBER); arrow(sc, 562, 356, AMBER); arrow(sc, 882, 214, GREEN); arrow(sc, 882, 356, PURPLE)
    sc.text(228, 466, 'DC5  12.8 V  45 W      DC6  0.0 V  0 W', 20, DIM)
    for i, (n, on) in enumerate([('POWER', True), ('SILENT', False)]):
        x = 228 + i * 357
        sc.rect(x, 504, 335, 202, '#06261B' if on else '#0C141B', GREEN if on else '#3a4a56', sw=2)
        sc.text(x + 167, 562, n, 28, GREEN if on else DIM, 'middle')
        sc.text(x + 167, 622, 'ON' if on else 'OFF', 28, GREEN if on else DIM, 'middle')
    sc.rect(942, 504, 335, 202, '#0C141B', '#3a4a56')
    sc.text(1109, 550, 'REVERSE ON', 28, DIM, 'middle')
    sc.text(1109, 600, 'TOP-UP 150 W', 28, AMBER, 'middle')
    sc.text(1109, 650, 'view only (BLUETTI app)', 20, DIM, 'middle')
    sc.mark(214, 210, 1); sc.mark(214, 376, 2); sc.mark(1262, 140, 3); sc.mark(1262, 306, 4)
    sc.mark(1010, 96, 5); sc.mark(743, 196, 6); sc.mark(214, 600, 7); sc.mark(1262, 600, 8); sc.mark(640, 476, 9)
    return sc


def charger1():
    sc = V.Screen()
    sc.status('B 2/8   S 0/5')
    sc.sidebar(4)
    sc.text(228, 71, 'Unit 4  Charger 1', 48, LIGHT)
    sc.text(1268, 84, 'WORKING', 28, GREEN, 'end')
    box(sc, 228, 200, 320, 184, AMBER, 'CAR BATTERY', '480 W', '13.9 V  12V lead')
    sc.rect(618, 200, 250, 184, '#082630', CYAN, sw=3)
    sc.text(743, 240, 'CHARGER', 28, CYAN, 'middle')
    sc.text(743, 296, 'mode: AUTO', 20, DIM, 'middle')
    box(sc, 940, 200, 337, 184, GREEN, 'TO STATION', '455 W', '25.4 V  17.9 A')
    arrow(sc, 562, 280, AMBER); arrow(sc, 882, 280, GREEN)
    sc.rect(228, 410, 1049, 60, '#0c141b', TILE_BD)
    sc.text(246, 426, 'TOTAL  IN 12.4 kWh   OUT 11.8 kWh', 28, DIM)
    for i, (n, on) in enumerate([('OUTPUT', True), ('SILENT', False)]):
        x = 228 + i * 357
        sc.rect(x, 504, 335, 202, '#06261B' if on else '#0C141B', GREEN if on else '#3a4a56', sw=2)
        sc.text(x + 167, 562, n, 28, GREEN if on else DIM, 'middle')
        sc.text(x + 167, 622, 'ON' if on else 'OFF', 28, GREEN if on else DIM, 'middle')
    sc.rect(942, 504, 335, 202, '#082630', SKY, sw=2)
    sc.text(1109, 562, 'TYPE  >', 28, SKY, 'middle')
    sc.text(1109, 622, 'A A A', 28, SKY, 'middle')
    sc.mark(214, 290, 1); sc.mark(1262, 206, 2); sc.mark(1090, 96, 3); sc.mark(214, 440, 4)
    sc.mark(214, 600, 5); sc.mark(1262, 600, 6)
    return sc


def cg1type():
    sc = V.Screen()
    sc.status('B 2/8   S 0/5')
    sc.sidebar(4)
    sc.text(228, 66, 'CHARGER 1  TYPE', 48, CYAN)
    sc.text(228, 130, 'Pick the reading that matches the BLUETTI app. Tap a row to switch A / B.', 20, DIM)
    rows = [('STATION POWER', 'A: R15513 = 455 W', 'B: port = 452 W', 'A'),
            ('32-BIT ORDER', 'A: in 480 / out 455 W', 'B: in 31457280 / out ...', 'A'),
            ('PORTS', 'A: car DC1 480 W, stn DC3 452 W', 'B: car DC3 452 W, stn DC2 0 W', 'A')]
    for i, (t, a, b, sel) in enumerate(rows):
        y = 170 + i * 112
        sc.rect(228, y, 1049, 100, TILE, TILE_BD)
        sc.text(244, y + 8, t, 28, SKY)
        sc.text(244, y + 56, a, 20, GREEN if sel == 'A' else DIM)
        sc.text(768, y + 56, b, 20, GREEN if sel == 'B' else DIM)
        sc.text(1257, y + 6, sel, 48, GREEN, 'end')
    sc.text(228, 520, 'raw  DC1 13.9V 480W   DC2 0.0V 0W   DC3 25.4V -452W   R15511 254  R15512 179', 20, DIM)
    sc.btn(228, 610, 240, 64, '< BACK', SKY, 28, '#0C141B', 1)
    sc.mark(214, 220, 1); sc.mark(1240, 160, 2); sc.mark(214, 530, 3)
    return sc


def slotdump():
    sc = V.Screen()
    sc.status('B 2/8   S 0/5')
    sc.sidebar(3, 'DEVICE')
    sc.text(250, 56, 'Unit 3  -  Charger 2', 48, CYAN)
    sc.text(250, 126, 'RATED CAPACITY (AUTO = model default)', 22, DIM)
    sc.rect(250, 158, 400, 80, TILE, CYAN, sw=2)
    sc.text(450, 184, '0 Wh  >', 28, LIGHT, 'middle')
    sc.btn(250, 520, 240, 70, 'RELINK', SKY, 28, '#0C141B', 1)
    sc.btn(510, 520, 240, 70, 'FORGET', AMBER, 28, '#0C141B', 1)
    sc.btn(770, 520, 240, 70, 'DUMP', SKY, 28, '#0C141B', 1)
    sc.btn(1030, 520, 220, 70, 'WIDE', CYAN, 28, '#0C141B')
    sc.text(770, 596, 'tap DUMP: short survey   WIDE: full survey   -> SD REGDUMPn.TXT', 14, DIM)
    sc.btn(250, 610, 240, 64, '< BACK', SKY, 28, '#0C141B', 1)
    sc.mark(890, 506, 1); sc.mark(1140, 506, 2)
    return sc


def check_table(rows, cols=('確認すること', 'アプリの値', 'Tab5 の値', '合う？')):
    data = [[Paragraph('<b>%s</b>' % G.esc(c), G.S['th']) for c in cols]]
    for r in rows:
        data.append([Paragraph(G.esc(r), G.S['td']), '', '', Paragraph('○ / ×', G.S['td'])])
    t = Table(data, colWidths=[64 * mm, 34 * mm, 34 * mm, G.CONTENT_W - 132 * mm], repeatRows=1,
              rowHeights=[None] + [9 * mm] * len(rows))
    t.setStyle(TableStyle([('GRID', (0, 0), (-1, -1), 0.5, G.RULE), ('BACKGROUND', (0, 0), (-1, 0), G.HEADBG),
                           ('VALIGN', (0, 0), (-1, -1), 'MIDDLE')]))
    return t


def body():
    B = []
    def h(t, need=0): B.append(('h', t, need))
    def p(t): B.append(('p', t))
    def b(l): B.append(('b', l))
    def c(t, x): B.append(('c', t, x))
    def raw(f): B.append(('raw', f))

    h('1. このテストでお願いしたいこと')
    p('Display Plus（Tab5）に、BLUETTI の DC 充電器「Charger 1」「Charger 2」の表示と操作を入れました。作者の手元に実機がないため、表示が BLUETTI アプリと合っているかを、実機をお持ちの方に確かめていただきたいのです。')
    b(['作業は「つないで、見比べて、記録を送る」だけです。プログラムの知識はいりません。',
       '所要時間の目安：30分〜1時間（Charger 1 は TYPE の確認があるので少し長め）。',
       'うまく表示されなくても失敗ではありません。その記録が一番の手がかりになります。'])
    c('安全のために', '車の発電機（オルタネーター）からの充電を見るときはエンジンをかけますが、Tab5 の操作と画面の撮影は必ず停車中に。走行中は操作しないでください。')

    h('2. 用意するもの')
    b(['Charger 1 または Charger 2 と、いつもの接続（車・ソーラー・ポータブル電源）',
       'Tab5（Display Plus）と microSD カード（記録とスクリーンショットの保存に使います）',
       'BLUETTI アプリが入ったスマホ（見比べ用）',
       'Tab5 と同じ Wi-Fi につながるスマホ（記録の取り出し用。テザリングでも可）'])

    h('3. 検証版（ベータ）を入れる')
    b(['Tab5 が Wi-Fi につながっていれば：SETUP → FIRMWARE の CHECK → UPDATE NOW（検証版を入れている場合）。',
       'まだ公開版の方は、PC の Chrome / Edge で https://xcygnus764.github.io/Bluetti-Tab5/flash-beta.html を開き、合言葉（作者から個別にお伝えします）を入れて書き込みます。',
       '書き込み後、FIRMWARE 画面の「Current」が ' + FW + ' になっていることを確認します。'])

    h('4. 充電器を登録する', 150 * mm)
    p('Charger は BLUETTI アプリと同時にはつながりません。アプリの Bluetooth 接続を解除し、アプリを終了してから始めます。')
    raw(lambda: [V.pic(V.device()),
                 V.marks_list([(1, 'DEVICE 画面の NEARBY に Charger が出たら「+ ADD」。出ない場合は RESCAN を押して、充電器を Tab5 に近づけます。'),
                               (2, 'ADD（CoreS3 子機があるときだけ）：AUTO のままで大丈夫です。'),
                               (3, 'RESCAN：一覧を消して探し直します。'),
                               (4, '登録できると左の一覧に入ります。このとき表示された名前（例：CHARGER2xxxx）をメモしてください。'),
                               (5, 'CoreS3 子機の状態です。今回は触らなくて大丈夫です。'),
                               (6, '子機の設定です。今回は触らなくて大丈夫です。')])])
    B.append(('t', ['出ないとき', 'やること'], [
        ['NEARBY に出ない', 'BLUETTI アプリの接続解除を確認。充電器の電源が入っているか確認。RESCAN。'],
        ['登録しても CONNECTING のまま', '1分待つ。変わらなければ号機の設定画面で RELINK。'],
        ['それでもだめ', '7章の「接続ログ」を取って送ってください。'],
    ], [48, 126]))

    h('5. Charger 2 の確認', 150 * mm)
    raw(lambda: [V.pic(charger2(), '図はイメージです（数値は例）。'),
                 V.marks_list([(1, 'SOLAR：ソーラー入力の電力・電圧・電流。'),
                               (2, 'CAR BATTERY：車のバッテリー側。＋は発電機からの充電、－は車のバッテリーへ送り返している（逆充電）。'),
                               (3, 'TO STATION：ポータブル電源へ送っている電力・電圧・電流。'),
                               (4, 'BATTERY PORT：電池ポート。＋は充電、－は放電（どちら向きかの確認が特に知りたいところです）。'),
                               (5, '充電しているポータブル電源の残量。わからないときは NO STATION。'),
                               (6, 'アプリで設定した充電電圧と最大電力。'),
                               (7, 'POWER / SILENT：押すと本体の電源・静音が切り替わります（10秒ほどで反映）。'),
                               (8, 'REVERSE：逆充電の設定。表示だけで、Tab5 からは変えられません。'),
                               (9, 'DC5 / DC6：まだ意味の分かっていない場所の生の数値です。DC HUB をお使いの方は、ここを見てください。')])])
    p('見比べ用のスマホで BLUETTI アプリを開き、同じ時の数値を次の表に書き込んでください（多少ずれても大丈夫です）。')
    raw(lambda: [check_table(['① ソーラーの電力（W）', '② 車のバッテリーの電力（W）と＋／－の向き',
                              '③ ポータブル電源への電力（W）', '④ 電池ポートの電力（W）と＋／－の向き',
                              '⑤ ポータブル電源の残量（%）', '⑥ 設定の充電電圧・最大電力',
                              '⑦ POWER を押すと本体が切り替わる', '⑦ SILENT を押すと本体が切り替わる',
                              '⑧ 逆充電の ON/OFF・方式']), Spacer(0, 6)])
    c('DC HUB をお使いの方へ', 'HUB から何も使っていないときと、HUB から機器（USB・冷蔵庫など）に電気を出しているときの2回、Charger 2 の画面をスクリーンショットで撮ってください（7章）。DC5 / DC6 のどちらが動くかで、HUB の場所が分かります。拡張バッテリー側の HUB D1 も、使っていれば同じように撮ってください。')
    c('POWER を押すと充電が止まります', '確認が終わったら、もう一度押して ON に戻してください。SILENT も元の設定に戻します。')

    h('6. Charger 1 の確認', 150 * mm)
    raw(lambda: [V.pic(charger1(), '図はイメージです（数値は例）。'),
                 V.marks_list([(1, 'CAR BATTERY：車のバッテリーの電圧、充電に使っている電力、バッテリーの種類（12V / 24V 鉛）。'),
                               (2, 'TO STATION：ポータブル電源へ送っている電力・電圧・電流。'),
                               (3, '状態：WORKING（充電中）／ STANDBY（待機）／ FAULT（故障）。'),
                               (4, 'これまでの累計の入力・出力（kWh）。'),
                               (5, 'OUTPUT / SILENT：出力と静音の切り替え（10秒ほどで反映）。'),
                               (6, 'TYPE：読み方の選択画面（次の図）。いまの選択が「A A A」のように出ます。')])])
    p('Charger 1 は、作者の資料どうしで読み方が食い違っているところが3つあります。TYPE 画面には、その3つについて「A の読み方」「B の読み方」の両方の数値を同時に出します。')
    raw(lambda: [V.pic(cg1type(), '図はイメージです（数値は例）。'),
                 V.marks_list([(1, '各行に A（左）と B（右）の数値。BLUETTI アプリに近い方の行を押して、緑の方を合わせます。'),
                               (2, '今の選択。押すたびに A ⇔ B。選んだ設定は保存されます。'),
                               (3, '生の値（作者用）。A も B も合わないときは、この行の写真を送ってください。')])])
    b(['STATION POWER：アプリの「ポータブル電源への出力（W）」に近い方。',
       '32-BIT ORDER：数百〜数千 W のふつうの数字になる方（片方は何千万のようなおかしな数字になります）。',
       'PORTS：アプリの「車側の電力」と「ポータブル電源側の電力」に、それぞれ近い方。'])
    raw(lambda: [check_table(['STATION POWER は A / B どちら？', '32-BIT ORDER は A / B どちら？',
                              'PORTS は A / B どちら？', '車のバッテリー電圧（V）', 'ポータブル電源への電力（W）',
                              '状態（WORKING など）がアプリと合う', 'OUTPUT を押すと本体が切り替わる',
                              'SILENT を押すと本体が切り替わる'],
                             ('確認すること', 'アプリの値', 'Tab5 の値 / 選択', '合う？')), Spacer(0, 6)])

    h('7. 記録を取る', 150 * mm)
    p('数値が合わないときに、作者が原因を調べるための記録です。合っていても、1回分を送っていただけると助かります。')
    raw(lambda: [V.pic(slotdump()),
                 V.marks_list([(1, 'DUMP：DEVICE 画面で Charger の行を押し、号機の設定画面の DUMP を押します。1分ほどで終わり、SD カードに REGDUMP○.TXT ができます。'),
                               (2, 'WIDE は今回は不要です。')])])
    B.append(('t', ['記録', '取り方'], [
        ['レジスタ記録', '上の DUMP。充電中と、止めているとき（できれば両方）。'],
        ['スクリーンショット', 'Tab5 の画面の一番上（ステータスバー）に指を置き、動かさずに押し続けます。音が2回鳴れば SD に SCR○○○.BMP が保存されます。Charger の画面と TYPE 画面を撮ってください。'],
        ['アプリの画面', '同じタイミングの BLUETTI アプリの画面を、スマホでスクリーンショット。'],
        ['接続ログ（つながらないとき）', 'スマホで http://bluetti.local/connlog を開き、全文をコピー。'],
    ], [42, 132]))

    h('8. 送るもの')
    p('スマホで http://bluetti.local/sd を開くと、SD カードのファイルが種類ごとに並びます。名前を押すと取り出せます。')
    b(['5章または6章の表（写真でも可）',
       'REGDUMP○.TXT（7章）',
       'Tab5 のスクリーンショット（SCR○○○.BMP）と、BLUETTI アプリのスクリーンショット',
       '登録したときに表示された名前（4章）',
       '気づいたこと（「矢印の向きが逆」「ボタンを押しても変わらない」など、なんでも）'])
    c('送り先', '作者（のんちゃん）に、いつもの LINE で送ってください。')
    c('非公式ツールです', 'BLUETTI 社・M5Stack 社とは関係ありません。テストはご自身の責任でお願いします。設定が変わった場合は BLUETTI アプリで元に戻せます。')
    return B


def main():
    out = sys.argv[1] if len(sys.argv) > 1 and sys.argv[1].endswith('.pdf') else os.path.join(G.ROOT, 'BLUETTI-Tab5-charger-test.pdf')
    blocks = body()
    orig = G.render_blocks
    G.render_blocks = V.render
    try:
        G.build_guide(out, 'Charger 1 / 2 テストのお願い', 'Charger テスト',
                      'Display Plus（Tab5）で BLUETTI Charger 1・Charger 2 が正しく表示・操作できるか、実機で確かめていただくための手順書です。',
                      [('p', '図を見ながら順番に進めてください。わからないところは飛ばして大丈夫です。')],
                      FW + ' ／ 非公式ツールです。BLUETTI 社・M5Stack 社とは関係ありません。', blocks)
    finally:
        G.render_blocks = orig


if __name__ == '__main__':
    main()
