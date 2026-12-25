# -*- coding: utf-8 -*-
"""
Easy guide with screen pictures (Display Plus / M5Stack Tab5).

The pictures are drawn here from the firmware's own layout (main/main.cpp
coordinates, 1280x720), so they match the device without photos. Numbered
amber marks on a picture are explained in the list under it.

    python scripts/make_easy_visual.py [out.pdf]
"""
import os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import make_guides as G
from reportlab.lib import colors
from reportlab.lib.units import mm
from reportlab.graphics.shapes import Drawing, Rect, String, Circle, Line, Group
from reportlab.platypus import Spacer, Paragraph, KeepTogether, Table, TableStyle

FW_VER = "fw 2026-12-25.192312（リリース版）"

from reportlab.pdfbase import pdfmetrics
from reportlab.pdfbase.ttfonts import TTFont
pdfmetrics.registerFont(TTFont('MPLUS', os.path.join(G.ROOT, 'fonts', 'MPLUS1p-Medium.ttf')))

# ---- device colours (main.cpp) ----
BG, SIDE, TILE, TILE_BD = '#0b0f17', '#0d151d', '#111c26', '#24323f'
CYAN, SKY, LIGHT, DIM = '#43e0f0', '#8fd0ff', '#e6f2f0', '#6f8794'
GREEN, AMBER, NAVBG = '#5fd38a', '#f5b53a', '#091320'
MARK = '#f5a623'


class Screen:
    """A 1280x720 Tab5 screen drawn at width w (points)."""
    def __init__(self, w=G.CONTENT_W, h_px=720):
        self.s = w / 1280.0
        self.hp = h_px
        self.d = Drawing(w, h_px * self.s)
        self.rect(0, 0, 1280, h_px, BG, None, r=14)

    def Y(self, y):
        return (self.hp - y) * self.s

    def rect(self, x, y, w, h, fill, stroke, r=8, sw=1.2):
        self.d.add(Rect(x * self.s, self.Y(y + h), w * self.s, h * self.s, rx=r * self.s, ry=r * self.s,
                        fillColor=colors.HexColor(fill) if fill else None,
                        strokeColor=colors.HexColor(stroke) if stroke else None,
                        strokeWidth=sw if stroke else 0))

    def text(self, x, y, t, size, col, anchor='start', font=None):
        # y is the top of the text, like LVGL; Japanese in M PLUS (the Tab5's font)
        if font is None:
            font = 'MPLUS' if any(ord(c) > 126 for c in t) else 'Helvetica'
        self.d.add(String(x * self.s, self.Y(y + size * 0.8), t, fontName=font,
                          fontSize=size * self.s, fillColor=colors.HexColor(col), textAnchor=anchor))

    def btn(self, x, y, w, h, t, col, size=26, fill='#082630', sw=2):
        self.rect(x, y, w, h, fill, col, sw=sw)
        self.text(x + w / 2, y + (h - size) / 2, t, size, col, 'middle')

    def mark(self, x, y, n):
        r = 24
        self.d.add(Circle(x * self.s, self.Y(y), r * self.s, fillColor=colors.HexColor(MARK),
                          strokeColor=colors.white, strokeWidth=1.2))
        self.d.add(String(x * self.s, self.Y(y) - 9 * self.s, str(n), fontName='Helvetica-Bold',
                          fontSize=26 * self.s, fillColor=colors.white, textAnchor='middle'))

    def ring(self, x, y, w, h):
        self.rect(x - 6, y - 6, w + 12, h + 12, None, MARK, r=12, sw=2.2)

    # common chrome
    def status(self, right='B ●●○○○○○○'):
        self.rect(0, 0, 1280, 56, '#2a62c8', None, r=0)
        self.text(16, 12, '22:10', 28, '#39F0DF')
        self.text(150, 12, '12月21日(日)  5℃', 28, LIGHT)
        self.text(440, 12, 'WiFi 192.168.10.103', 28, GREEN)
        self.text(760, 12, 'BAT 100%', 28, AMBER)
        self.text(1256, 14, right, 24, GREEN, 'end')

    def sidebar(self, unit=1, active=None):
        self.rect(0, 56, 210, 664, SIDE, '#223A49', r=0)
        self.rect(16, 72, 178, 112, '#082630', CYAN, sw=2)
        self.text(34, 84, str(unit), 48, CYAN)
        self.text(80, 106, '号機', 28, CYAN)
        self.text(160, 106, '>', 28, CYAN)
        for i, n in enumerate(['統計', '設定', 'ライト', '機器']):
            col = CYAN if n == active else '#C9DCE6'
            self.rect(16, 216 + i * 124, 178, 104, '#162a8a', CYAN if n == active else '#2B4150')
            self.text(105, 216 + i * 124 + 36, n, 30, col, 'middle')

    def row(self, y, title, sub='', col=None, more=True, right=None, x=250, w=990, h=92, fill='#0C141B', bd='#2B4150'):
        """a settings-style list row"""
        self.rect(x, y, w, h, fill, bd)
        self.text(x + 24, y + 12, title, 28, col or LIGHT)
        if sub:
            self.text(x + 24, y + 54, sub, 20, DIM)
        if right:
            self.text(x + w - 24, y + 30, right, 26, SKY, 'end')
        if more:
            self.text(x + w - 24, y + 30, '>', 28, SKY, 'end')

    def section(self, y, t, x=258):
        self.text(x, y + 18, t, 28, CYAN)


def pic(sc, caption=None):
    out = [sc.d]
    if caption:
        out.append(Spacer(0, 2))
        out.append(Paragraph(G.esc(caption), G.S['foot']))
    return KeepTogether(out + [Spacer(0, 6)])


def marks_list(items):
    """[(n, text)] -> table with amber numbers."""
    rows = []
    for n, t in items:
        rows.append([Paragraph('<font color="%s"><b>%s</b></font>' % (MARK, n), G.S['td']),
                     Paragraph(G.esc(t), G.S['td'])])
    t = Table(rows, colWidths=[8 * mm, G.CONTENT_W - 8 * mm])
    t.setStyle(TableStyle([('VALIGN', (0, 0), (-1, -1), 'TOP'),
                           ('TOPPADDING', (0, 0), (-1, -1), 2), ('BOTTOMPADDING', (0, 0), (-1, -1), 3),
                           ('LEFTPADDING', (0, 0), (-1, -1), 2)]))
    return t


# =========================================================================
#  pictures (Japanese screens, from main/main.cpp coordinates)
# =========================================================================
def dashboard():
    sc = Screen()
    sc.status()
    sc.sidebar(1)
    sc.text(250, 70, '1号機  AORA300', 48, LIGHT)
    sc.text(690, 70, '85%', 48, GREEN)
    sc.text(830, 70, '充電', 48, GREEN)
    sc.text(1124, 84, '満充電まで', 28, GREEN, 'end')
    sc.text(1250, 70, '2:10', 48, GREEN, 'end')
    tiles = [('残量', '2560 Wh'), ('AC 入力', '430 W'), ('DC 入力', '0 W'),
             ('温度', '23 C'), ('AC 出力', '65 W'), ('DC 出力', '12 W')]
    for i, (k, v) in enumerate(tiles):
        x, y = 250 + (i % 3) * 336, 142 + (i // 3) * 118
        sc.rect(x, y, 320, 104, TILE, TILE_BD)
        sc.text(x + 16, y + 12, k, 24, DIM)
        sc.text(x + 304, y + 50, v, 40, LIGHT, 'end')
    sc.rect(250, 392, 1000, 100, '#0c141b', TILE_BD)
    sc.text(274, 424, '直近1時間', 34, CYAN)
    sc.text(560, 424, '入力 320 Wh', 34, LIGHT)
    sc.text(860, 424, '出力 90 Wh', 34, LIGHT)
    for i, (t, on) in enumerate([('AC\nオン', True), ('DC\nオフ', False), ('LED\nオフ', False)]):
        x = 250 + i * 336
        sc.rect(x, 520, 320, 170, '#1d7a62' if on else '#173a6e', GREEN if on else TILE_BD, sw=2)
        a, b = t.split('\n')
        sc.text(x + 160, 566, a, 34, LIGHT, 'middle')
        sc.text(x + 160, 616, b, 34, LIGHT, 'middle')
    sc.mark(200, 190, 1); sc.mark(232, 96, 2); sc.mark(1262, 120, 3)
    sc.mark(232, 220, 4); sc.mark(232, 442, 5); sc.mark(232, 600, 6); sc.mark(410, 28, 7)
    return sc


def overview():
    sc = Screen()
    sc.status()
    sc.sidebar(1)
    sc.text(250, 66, '全号機', 44, CYAN)
    sc.btn(1020, 60, 72, 54, '<', CYAN, 28)
    sc.text(1110, 70, '1/4', 28, LIGHT)
    sc.btn(1172, 60, 72, 54, '>', CYAN, 28)
    cards = [('1号機  AORA300', '85%'), ('2号機  AC200L', '63%'),
             ('3号機  AORA100', '56%'), ('4号機  AC60P', '65%')]
    for k, (t, soc) in enumerate(cards):
        x, y = 250 + (k % 2) * 517, 128 + (k // 2) * 294
        sc.rect(x, y, 497, 274, TILE, CYAN if k == 0 else TILE_BD, sw=2 if k == 0 else 1)
        sc.text(x + 24, y + 20, t, 28, LIGHT)
        sc.text(x + 24, y + 80, soc, 48, LIGHT)
        sc.btn(x + 24, y + 190, 140, 58, 'AC', GREEN, 26, '#0E2A1C')
        sc.btn(x + 180, y + 190, 140, 58, 'DC', DIM, 26, TILE)
    sc.mark(1004, 87, 1); sc.mark(232, 160, 2); sc.mark(450, 348, 3)
    return sc


def device():
    sc = Screen()
    sc.status()
    sc.sidebar(1, '機器')
    sc.text(250, 56, '機器', 48, CYAN)
    sc.text(250, 118, '登録済  2 / 13（スクロールで続き）', 18, DIM)
    regs = [('1号機', 'AORA300', '接続済', '残量 85%', 'Tab5', SKY),
            ('2号機', 'AC200L', '接続済', '残量 61%', 'Tab5', SKY),
            ('3号機', '- 空き -', '', '', '', DIM)]
    for i, (u, m, st, soc, via, mc) in enumerate(regs):
        y = 146 + i * 129
        sc.rect(250, y, 480, 118, TILE, CYAN if i == 0 else TILE_BD, sw=2 if i == 0 else 1)
        sc.text(270, y + 18, u, 28, LIGHT)
        sc.text(400, y + 18, m, 28, mc)
        if st:
            sc.text(270, y + 66, st, 28, GREEN)
            sc.text(472, y + 66, soc, 28, LIGHT)
            sc.text(714, y + 66, via, 24, LIGHT, 'end')
            sc.text(714, y + 12, '設定 >', 20, SKY, 'end')
        else:
            sc.text(270, y + 74, '右の号機をタップで追加', 20, DIM)
    sc.text(770, 86, '近くの号機', 22, DIM)
    sc.text(770, 112, '（タップで登録）', 22, DIM)
    sc.btn(1090, 62, 150, 92, '再検索', CYAN, 28)
    near = [('AORA100', 'AA:BB:CC:11:22:33', '-62 dBm', False),
            ('AORA300', 'AA:BB:CC:77:88:99', '-55 dBm', True)]
    for i, (n, mac, rs, reg) in enumerate(near):
        y = 166 + i * 100
        sc.rect(770, y, 470, 88, '#0a1016' if reg else TILE, TILE_BD if reg else CYAN, sw=1 if reg else 2)
        sc.text(788, y + 10, n, 28, DIM if reg else LIGHT)
        sc.text(788, y + 54, mac, 20, DIM)
        sc.text(1222, y + 58, rs, 20, DIM, 'end')
        if reg:
            sc.text(1222, y + 14, '登録済', 20, GREEN, 'end')
        else:
            sc.text(1222, y + 12, '+ 追加', 28, CYAN, 'end')
    sc.btn(250, 668, 200, 50, '< 戻る', SKY, 26, '#0C141B', 1)
    sc.mark(752, 210, 1); sc.mark(1258, 108, 2); sc.mark(740, 205, 3)
    return sc


def slot():
    sc = Screen()
    sc.status()
    sc.sidebar(1, '機器')
    sc.text(250, 56, '1号機  -  AORA300', 48, CYAN)
    sc.text(250, 126, '定格容量', 26, DIM)
    sc.rect(250, 158, 400, 80, TILE, CYAN, sw=2)
    sc.text(450, 184, '2764 Wh  >', 28, LIGHT, 'middle')
    sc.text(670, 182, '手動設定中', 28, AMBER)
    sc.text(840, 126, '拡張バッテリー', 26, DIM)
    sc.rect(840, 158, 300, 80, TILE, CYAN, sw=2)
    sc.text(990, 184, '0 Wh  >', 28, LIGHT, 'middle')
    for y, t, v in ((258, 'AC 待機電力', '10 W'), (386, 'DC 待機電力', '5 W')):
        sc.text(250, y, t, 26, DIM)
        sc.btn(250, y + 34, 80, 64, '-', CYAN, 32)
        sc.text(420, y + 50, v, 30, LIGHT, 'middle')
        sc.btn(510, y + 34, 80, 64, '+', CYAN, 32)
    sc.btn(250, 520, 240, 70, '再接続', SKY, 28, '#0C141B', 1)
    sc.btn(510, 520, 240, 70, '削除', '#F08080', 28, '#2A1012', 1)
    sc.btn(770, 520, 240, 70, 'BT パスワード', CYAN, 26, '#0C141B')
    sc.btn(250, 610, 240, 64, '< 戻る', SKY, 28, '#0C141B', 1)
    sc.btn(510, 610, 300, 64, '充電の設定 >', CYAN, 26, '#0C141B')
    sc.mark(232, 198, 1); sc.mark(826, 182, 2); sc.mark(1162, 198, 3); sc.mark(620, 324, 4)
    sc.mark(232, 555, 5); sc.mark(770, 555, 6); sc.mark(1030, 555, 7); sc.mark(832, 642, 8)
    return sc


def stats(single=False):
    sc = Screen()
    sc.status()
    sc.sidebar(1, '統計')
    sc.text(250, 56, '統計', 48, CYAN)
    sc.text(440, 66, '1号機    2026-12-21', 28, SKY)
    for i, n in enumerate(['24H', '日', '月']):
        on = i == 0
        sc.btn(828 + i * 146, 58, 126, 52, n, CYAN if on else SKY, 26, '#082630' if on else '#0C141B', 2 if on else 1)
    import math
    def line(x, y, w, h, pts, col):
        n = len(pts)
        for k in range(n - 1):
            x1 = x + 10 + (w - 20) * k / (n - 1); x2 = x + 10 + (w - 20) * (k + 1) / (n - 1)
            y1 = y + h - 8 - (h - 16) * pts[k]; y2 = y + h - 8 - (h - 16) * pts[k + 1]
            sc.d.add(Line(x1 * sc.s, sc.Y(y1), x2 * sc.s, sc.Y(y2), strokeColor=colors.HexColor(col), strokeWidth=2.2 * sc.s * 1.5))
    soc = [0.62, 0.6, 0.58, 0.57, 0.57, 0.56, 0.56, 0.55, 0.6, 0.75, 0.86, 0.9, 0.9, 0.9, 0.89, 0.88, 0.86, 0.84, 0.82, 0.8, 0.79, 0.78, 0.76, 0.72]
    pin = [0, 0.1, 0.08, 0, 0, 0, 0, 0, 0.3, 0.95, 0.97, 0.35, 0.1, 0.05, 0.1, 0.05, 0.08, 0, 0, 0, 0, 0.05, 0.3, 0.32]
    pout = [0.05, 0.25, 0.22, 0.05, 0.05, 0.05, 0.05, 0.08, 0.1, 0.35, 0.35, 0.2, 0.12, 0.1, 0.12, 0.15, 0.1, 0.12, 0.25, 0.1, 0.1, 0.1, 0.12, 0.12]
    if single:
        sc.text(250, 112, '電力  入力 / 出力（平均 W）  -  2026-12-21  -  時間ごと', 20, DIM)
        sc.rect(336, 140, 904, 492, TILE, TILE_BD)
        for k, v in enumerate(['900W', '450W', '0W']):
            sc.text(326, 146 + k * 236, v, 20, DIM, 'end')
        line(336, 140, 904, 492, pin, GREEN); line(336, 140, 904, 492, pout, SKY)
        sc.text(350, 360, '<', 48, SKY)
        sc.btn(250, 646, 740, 60, '最大 入力 900W  出力 299W  最低残量 55%', LIGHT, 26, TILE, 1)
        sc.btn(1006, 646, 234, 60, '3つのグラフ', CYAN, 26, '#0C141B')
        sc.mark(300, 386, 1); sc.mark(788, 386, 2); sc.mark(1123, 676, 3)
        return sc
    sc.text(250, 112, '残量 (%)  -  2026-12-21  -  時間ごと', 16, DIM)
    sc.rect(250, 132, 990, 156, TILE, TILE_BD); line(250, 132, 990, 156, soc, GREEN)
    sc.text(250, 300, '電力  入力 / 出力（平均 W）', 16, DIM)
    sc.rect(250, 320, 990, 156, TILE, TILE_BD); line(250, 320, 990, 156, pin, GREEN); line(250, 320, 990, 156, pout, SKY)
    sc.text(262, 370, '<', 48, SKY)
    sc.rect(250, 486, 990, 150, TILE, TILE_BD)
    sc.text(266, 494, '電力量 (Wh)', 16, DIM)
    for k in range(24):
        h1 = int(70 * pin[k]); h2 = int(70 * pout[k])
        cx = 266 + k * 40
        if h1: sc.rect(cx, 600 - h1, 16, h1, GREEN, None, r=1)
        if h2: sc.rect(cx + 17, 600 - h2, 16, h2, SKY, None, r=1)
    sc.btn(250, 646, 990, 60, '最大 入力 900W  出力 299W  最低残量 55%', LIGHT, 26, TILE, 1)
    sc.mark(1010, 84, 1); sc.mark(290, 400, 2); sc.mark(745, 400, 3)
    return sc


def settings():
    sc = Screen()
    sc.status()
    sc.sidebar(1, '設定')
    sc.text(250, 56, '設定', 48, CYAN)
    y = 128
    for a, b, now in (('ネットワーク', 'Wi-Fi、テザリング、Siri', '192.168.1.23'), ('画面と音', '明るさ、音量、色、画面オフ', ''),
                      ('BLUETTI', 'パスワード、USB 接続、CoreS3 サブユニット', ''), ('時計と保存', '時計、外気温、SD カード、バックアップ', ''),
                      ('電源・サポート', 'Tab5 の充電、省電力、ニックネーム、ログ', '')):
        sc.row(y, a, b)
        if now: sc.text(1170, y + 32, now, 28, SKY, 'end')
        y += 102
    sc.mark(232, 172, 1); sc.mark(232, 274, 2); sc.mark(232, 580, 3)
    return sc


# ---- the white look, drawn by turning the palette over like the firmware's TC() ----
import colorsys
def _light(h):
    r, g, b = [int(h[i:i + 2], 16) / 255 for i in (1, 3, 5)]
    H, L, S = colorsys.rgb_to_hls(r, g, b)
    L = 1 - L
    if 0.30 < L < 0.74: L = 0.30 + (L - 0.30) * 0.25
    if L >= 0.74: S *= 0.6
    r, g, b = colorsys.hls_to_rgb(H, L, S)
    return '#%02x%02x%02x' % tuple(int(x * 255 + .5) for x in (r, g, b))

def light_look(fn, raw):
    """draw fn() with the light palette; raw = colours kept as they are (tabs, buttons)"""
    orig = colors.HexColor
    def hc(v, *a, **k):
        if isinstance(v, str) and v.startswith('#') and len(v) == 7 and v.lower() != MARK.lower():
            v = raw.get(v.lower()) or _light(v)
        return orig(v, *a, **k)
    colors.HexColor = hc
    try:
        return fn()
    finally:
        colors.HexColor = orig

def dashboard_light():
    raw = {'#162a8a': '#5E8FE8', '#c9dce6': '#FFFFFF', '#2a62c8': '#D3E0EA',
           '#1d7a62': '#26A86B', '#173a6e': '#5E8FE8'}
    def f():
        sc = dashboard()
        return sc
    return light_look(f, raw)

def alsth():
    sc = Screen()
    sc.status()
    sc.sidebar(1, '設定')
    sc.text(250, 56, '明るさの切り替え', 48, CYAN)
    sc.text(700, 56, 'いま：52（明るい）', 48, GREEN)
    rows = [(130, '色：この値以下で暗い背景', CYAN, 30, 150, '30'),
            (250, '明るさ：この値以下で暗く', GREEN, 30, 150, '30'),
            (370, '暗いときの画面の明るさ', AMBER, 20, 100, '20%')]
    for y, title, col, v, hi, vt in rows:
        sc.text(250, y, title, 28, DIM)
        sc.rect(250, y + 44, 640, 30, TILE, None, r=15)
        sc.rect(250, y + 44, int(640 * v / hi), 30, col, None, r=15)
        sc.text(920, y + 34, vt, 48, LIGHT)
    sc.text(250, 500, 'どちらも +10 で元に戻ります。明るさは値 +40 でいちばん明るくなります。', 20, DIM)
    sc.text(250, 532, '0 ＝ 切り替えない。カメラを指で隠すと暗いときの値が分かります。', 20, DIM)
    sc.btn(250, 626, 240, 64, '< 戻る', SKY, 28, fill='#0C141B')
    sc.mark(682, 72, 1); sc.mark(232, 146, 2); sc.mark(232, 266, 3); sc.mark(232, 386, 4)
    return sc


def nickname():
    sc = Screen()
    sc.status()
    sc.text(40, 56, 'ニックネーム', 48, CYAN)
    sc.text(40, 126, 'ログを送るときの名前です。開発者が誰のログか分かるように使います。', 22, LIGHT)
    sc.text(40, 158, '英数字で 2〜20 文字。あとで設定から変えられます。', 22, DIM)
    sc.rect(40, 270, 480, 60, TILE, CYAN, sw=2)
    sc.text(52, 284, 'nonchan', 28, LIGHT)
    keys = 'qwertyuiop'
    for i, k in enumerate(keys):
        sc.btn(250 + i * 100, 384, 96, 60, k, LIGHT, 28, '#173a6e', 1)
    keys = 'asdfghjkl'
    for i, k in enumerate(keys):
        sc.btn(300 + i * 100, 450, 96, 60, k, LIGHT, 28, '#173a6e', 1)
    sc.btn(1170, 582, 90, 60, 'OK', GREEN, 28, '#173a6e', 1)
    sc.mark(22, 300, 1); sc.mark(1150, 612, 2)
    return sc


def diag():
    sc = Screen()
    sc.status()
    sc.sidebar(1, '設定')
    sc.text(250, 56, '診断とログ', 48, CYAN)
    sc.btn(1010, 56, 240, 60, '< 戻る', SKY, 28, '#0C141B', 1)
    y = 124
    sc.row(y, '1号機  AORA300', '接続中  -  タップで次の号機', GREEN, False); y += 102
    sc.section(y, '開発者に送る（Discord）'); y += 66
    sc.row(y, '今すぐログを送る', 'nonchan として  -  ログをまとめて ZIP で', more=False); y += 102
    sc.row(y, '異常な再起動のあと自動で送る', 'オン  -  タップでオフ', more=False); y += 102
    sc.section(y, 'スマホに送る'); y += 66
    sc.row(y, 'ログをまとめて ZIP で', 'QR を出します。スマホで ZIP を保存して LINE で送れます')
    sc.mark(232, 360, 1); sc.mark(232, 462, 2); sc.mark(232, 630, 3)
    return sc


def diag2():
    sc = Screen()
    sc.status()
    sc.sidebar(1, '設定')
    sc.text(250, 56, '診断とログ', 48, CYAN)
    y = 124
    sc.section(y, 'レジスタ調査（読むだけ）'); y += 66
    sc.row(y, 'レジスタ調査', '実行中 42%  -  タップで停止', AMBER, False, 'SD: REGDUMP1.TXT'); y += 102
    sc.section(y, 'フレームログ'); y += 66
    sc.row(y, 'フレームログ', '開始してから再接続', LIGHT, False, 'SD: FLOG1.TXT'); y += 102
    sc.row(y, '再接続', '号機をつなぎ直す（報告を記録するため）', LIGHT, False); y += 102
    sc.section(y, 'ブラウザで取り出す'); y += 66
    sc.row(y, 'SD のファイル一覧', '同じ Wi-Fi のスマホ・PC のブラウザで開く', GREEN, False, 'http://192.168.10.103/sd')
    sc.mark(232, 236, 1); sc.mark(1262, 236, 2); sc.mark(232, 404, 3); sc.mark(232, 506, 4); sc.mark(232, 674, 5)
    return sc


def logqr():
    sc = Screen()
    sc.status()
    sc.sidebar(1, '設定')
    sc.text(250, 56, 'ログをまとめて ZIP で', 48, CYAN)
    sc.rect(250, 140, 360, 360, '#ffffff', None, r=4)
    import random
    rnd = random.Random(7)
    for yy in range(25):
        for xx in range(25):
            corner = (xx < 7 and yy < 7) or (xx > 17 and yy < 7) or (xx < 7 and yy > 17)
            if corner:
                on = xx in (0, 6, 18, 24) or yy in (0, 6, 18, 24) or (2 <= xx % 18 <= 4 and 2 <= yy % 18 <= 4)
            else:
                on = rnd.random() < 0.45
            if on:
                sc.rect(262 + xx * 13.4, 152 + yy * 13.4, 13.4, 13.4, '#000000', None, r=0)
    for i, t in enumerate(['1. スマホを Tab5 と同じ Wi-Fi に', '2. カメラでこの QR を読む',
                           '3. ZIP をダウンロード', '4. LINE でファイルを送る']):
        sc.text(640, 160 + i * 56, t, 28, LIGHT)
    sc.text(640, 400, 'http://192.168.10.103/logs.zip', 20, SKY)
    sc.mark(232, 320, 1); sc.mark(622, 176, 2)
    return sc


def handsfree():
    sc = Screen()
    sc.status()
    sc.sidebar(1, '設定')
    sc.text(250, 56, 'ハンズフリーと Siri', 48, CYAN)
    y = 128
    for n, (a, b, now) in enumerate((('ドングルをハンズフリー機器にする', 'Siri でテザリングを起こすだけ', 'オン'), ('iPhone とのペアリング', '最初に 1 回だけ', '登録済み'),
                      ('自動で Siri を呼ぶ', 'ネットがないとき、昼も夜も無音で', 'オン'), ('家に着いたら共有をオフ', '自宅の Wi-Fi に 1 分つながったら', 'オン'),
                      ('共有をオン', '今すぐ Bluetooth で Siri に頼みます', ''))):
        sc.row(y, a, b, more=n == 1)
        if now: sc.text(1170 if n == 1 else 1216, y + 32, now, 28, SKY, 'end')
        sc.mark(232, y + 46, n + 1)
        y += 102
    return sc


def firmware():
    sc = Screen()
    sc.status()
    sc.sidebar(1, '設定')
    sc.text(250, 56, 'ファームウェア更新', 48, CYAN)
    sc.text(250, 140, '現在：2026-12-21.014858   （release チャンネル）', 28, LIGHT)
    sc.text(250, 210, '新しい版があります：2026-12-28.090000', 28, GREEN)
    sc.btn(250, 340, 300, 90, '確認', CYAN, 28, '#0C141B')
    sc.btn(580, 340, 360, 90, '今すぐ更新', GREEN, 28, '#06261B')
    sc.btn(960, 340, 290, 90, 'ベータ版へ', SKY, 28, '#0C141B')
    sc.text(250, 452, '登録した号機と設定はそのまま残ります。', 28, DIM)
    sc.text(250, 494, '更新後に起動できないときは、自動で今の版に戻ります。', 28, DIM)
    sc.btn(250, 610, 240, 64, '< 戻る', SKY, 28, '#0C141B', 1)
    sc.btn(960, 610, 280, 64, 'C6 無線チップ', CYAN, 26, '#0C141B')
    sc.mark(232, 385, 1); sc.mark(958, 360, 2); sc.mark(1262, 385, 3); sc.mark(942, 642, 4)
    return sc


def c6radio():
    sc = Screen()
    sc.status('B ●●○')
    sc.sidebar(1, '設定')
    sc.text(250, 56, 'C6 無線チップ', 48, CYAN)
    sc.text(250, 140, '今：工場出荷版   Bluetooth 3台', 28, LIGHT)
    sc.text(250, 205, '2.13.50 を書き込めます。', 28, GREEN)
    sc.btn(250, 300, 300, 90, '確認', CYAN, 28, '#0C141B')
    sc.btn(580, 300, 380, 90, '2.13.50 を書く', GREEN, 28, '#0C141B')
    sc.btn(980, 300, 260, 90, '標準版（3台）', SKY, 26, '#0C141B')
    sc.text(250, 430, 'C6 チップは Wi-Fi と Bluetooth を受け持ちます。標準版は3台、最新版（2.13.50）は5台まで。', 20, DIM)
    sc.text(250, 464, '登録した号機と設定は残ります。再起動後に号機はつなぎ直します。', 20, DIM)
    sc.btn(250, 610, 240, 64, '< 戻る', SKY, 28, '#0C141B', 1)
    sc.mark(232, 345, 1); sc.mark(958, 345, 2); sc.mark(1220, 30, 3); sc.mark(1252, 345, 4)
    return sc


def cores3():
    """Tab5 + CoreS3 by cable (not a screen)."""
    w = G.CONTENT_W
    d = Drawing(w, 62 * mm)
    s = w / 1280.0
    def R(x, y, ww, hh, f, st, r=14, sw=1.5):
        d.add(Rect(x * s, (500 - y - hh) * s, ww * s, hh * s, rx=r * s, ry=r * s,
                   fillColor=colors.HexColor(f) if f else None, strokeColor=colors.HexColor(st), strokeWidth=sw))
    def T(x, y, t, size, col, a='middle', font=G.FONT):
        d.add(String(x * s, (500 - y - size * 0.8) * s, t, fontName=font, fontSize=size * s,
                     fillColor=colors.HexColor(col), textAnchor=a))
    R(40, 60, 560, 340, '#e9eef2', '#5b6b7b'); R(70, 90, 500, 260, BG, '#5b6b7b', 8)
    T(320, 200, 'Tab5', 56, CYAN, font='Helvetica')
    R(600, 300, 40, 40, '#cfd8df', '#5b6b7b', 4); T(620, 360, 'USB-A', 22, '#5b6b7b')
    d.add(Line(640 * s, (500 - 320) * s, 880 * s, (500 - 320) * s, strokeColor=colors.HexColor('#1f2a37'), strokeWidth=3))
    T(760, 270, 'USB A-C ケーブル', 26, '#1f2a37'); T(760, 340, '（データ通信対応）', 22, '#5b6b7b')
    R(880, 160, 300, 300, '#2b2f36', '#5b6b7b'); R(910, 190, 240, 180, BG, '#5b6b7b', 6)
    T(1030, 255, 'CoreS3', 40, GREEN, font='Helvetica'); T(1030, 420, '子機', 26, '#ffffff')
    return d


# =========================================================================
#  text
# =========================================================================
MODELS = [
 ('AORA シリーズ', None, None), ('AORA10', '○', ''), ('AORA30mini', '○', ''), ('AORA30 V2', '○', ''),
 ('AORA80', '○', ''), ('AORA100', '○', ''), ('AORA100mini', '○', ''), ('AORA100 V2', '○', ''),
 ('AORA200 V2（Elite 200 V2）', '○', 'Elite 200 V2 で確認（同じ機種）'),
 ('AORA300（Elite 300）', '○', ''),
 ('AC シリーズ', None, None), ('AC2A', '○', ''), ('AC50B', '○', ''), ('AC60', '○', '拡張 B80 対応（台数で容量）'),
 ('AC60P', '○', '拡張 B80P 対応（台数で容量）'), ('AC70', '○', ''), ('AC180', '○', ''),
 ('AC200L', '○', '拡張 B300K 対応（パック切替）'), ('AC240', '○', ''),
 ('その他', None, None), ('Apex 300', '○', ''), ('EB3A', '○', 'LED 操作 OK／セル画面は非対応'),
 ('FridgePower', '×', '未対応'), ('Handsfree 1', '○', ''), ('Handsfree 2', '○', ''), ('Pioneer Na', '○', ''),
 ('BLUETTI Charger 1', '○', '走行充電器。W・V・A と車の電圧、出力・静音の ON/OFF'), ('BLUETTI Charger 2', '○', '走行充電器。ソーラー・車・PPS・BLUETTI電池の W、車の電圧と D+ ON/OFF、システム・静音、充電電圧と最大 W の設定、逆充電'),
]


def model_table():
    data = [[Paragraph('<b>機種</b>', G.S['th']), Paragraph('<b>対応</b>', G.S['th']), Paragraph('<b>備考</b>', G.S['th'])]]
    st = [('VALIGN', (0, 0), (-1, -1), 'TOP'), ('BACKGROUND', (0, 0), (-1, 0), G.HEADBG),
          ('LINEBELOW', (0, 0), (-1, -1), 0.4, G.RULE), ('TOPPADDING', (0, 0), (-1, -1), 2.5),
          ('BOTTOMPADDING', (0, 0), (-1, -1), 2.5), ('ALIGN', (1, 0), (1, -1), 'CENTER')]
    colmap = {'○': '#1d8a4a', '△': '#b07a00', '×': '#c0392b'}
    for n, mk, note in MODELS:
        r = len(data)
        if mk is None:
            data.append([Paragraph('<b>' + G.esc(n) + '</b>', G.S['td']), '', ''])
            st.append(('SPAN', (0, r), (-1, r)))
            st.append(('TEXTCOLOR', (0, r), (-1, r), G.TEAL))
        else:
            data.append([Paragraph(G.esc(n), G.S['td']),
                         Paragraph('<font color="%s"><b>%s</b></font>' % (colmap[mk], mk), G.S['td']),
                         Paragraph(G.esc(note), G.S['td'])])
    t = Table(data, colWidths=[52 * mm, 16 * mm, G.CONTENT_W - 68 * mm], repeatRows=1)
    t.setStyle(TableStyle(st))
    return t


def steps(items):
    """numbered steps in a soft box: [(title, text)]"""
    rows = []
    for k, (t, x) in enumerate(items):
        rows.append([Paragraph('<font color="#ffffff"><b>%d</b></font>' % (k + 1), G.S['td']),
                     Paragraph('<b>%s</b><br/>%s' % (G.esc(t), G.esc(x)), G.S['td'])])
    tb = Table(rows, colWidths=[8 * mm, G.CONTENT_W - 8 * mm])
    st = [('VALIGN', (0, 0), (-1, -1), 'TOP'), ('TOPPADDING', (0, 0), (-1, -1), 4),
          ('BOTTOMPADDING', (0, 0), (-1, -1), 5), ('LINEBELOW', (0, 0), (-1, -2), 0.4, G.RULE)]
    for r in range(len(rows)):
        st.append(('BACKGROUND', (0, r), (0, r), G.TEAL))
        st.append(('ALIGN', (0, r), (0, r), 'CENTER'))
    tb.setStyle(TableStyle(st))
    return tb


class Raw:
    def __init__(self, f): self.f = f


def body():
    B = []
    def h(t, need=0): B.append(('h', t, need))
    def p(t): B.append(('p', t))
    def b(l): B.append(('b', l))
    def c(t, x): B.append(('c', t, x))
    def t(hd, rows, w): B.append(('t', hd, rows, w))
    def raw(f): B.append(('raw', f))

    h('1. Display Plus でできること')
    b(['BLUETTI のポータブル電源に Bluetooth で直接つなぎ、残量・入出力・残り時間を大きく表示します。スマホもインターネットもいりません。',
       'AC / DC 出力をタッチで切り替えます。Wi-Fi につなぐと、Siri やスマホのブラウザからも操作できます。',
       '1台の Tab5 で最大10台まで（工場出荷のままなら3台、C6 の改良版で5台、CoreS3 子機でさらに5台）。',
       '画面は日本語です（設定で English にも切り替えられます）。',
       '統計のグラフ、microSD への記録と自動バックアップ、ログの送信（開発者への不具合報告）ができます。',
       '新しい版は Tab5 だけで更新できます（PC 不要）。'])
    raw(lambda: [Spacer(0, 2), Paragraph('対応機種（○ 対応 ／ △ 未確認 ／ × 非対応）', G.S['body']), model_table(), Spacer(0, 6)])

    h('2. 用意するもの')
    t(['もの', 'ポイント'], [
        ['M5Stack Tab5', '電池（NP-F550）は別売り。USB 給電だけでも動きます。'],
        ['USB-C ケーブル', 'データ通信対応のもの（充電専用は不可）。最初の書き込みだけ使います。'],
        ['PC（Chrome / Edge）', '最初の1回だけ。以後は Wi-Fi で更新できます。'],
        ['microSD カード（任意）', '32GB 以下・FAT32。設定のバックアップ・記録・ログ用。'],
        ['CoreS3 と USB A-C ケーブル（任意）', '6台以上つなぐときだけ。'],
    ], [48, 126])
    c('Tab5 の入手先', 'M5Stack Tab5（型番M5STACK-C145）を選びます。おすすめは国内正規販売店のスイッチサイエンスです。値段は税込11,044円（2026-12-20時点）。千石電商秋葉原本店などの店頭にもあります。Amazonなどでは17,000円前後のものが多く割高です。値段や在庫は変わるので、買う前にお店のページで確認してください。')
    p('スイッチサイエンスの Tab5：https://www.switch-science.com/products/10378')
    p('バッテリーの例（Amazon、NLC の NP-F570 / NP-F550 互換）：https://www.amazon.co.jp/dp/B006OHPQA2　ソニーのビデオカメラ用と同じ NP-F 型のリチウムイオン電池（7.2〜7.4V）を選んでください。')

    h('3. 書き込みと初めての起動', 120 * mm)
    raw(lambda: [steps([
        ('書き込みページを開く', 'PC の Chrome / Edge で https://xcygnus764.github.io/Bluetti-Tab5/flash.html を開きます。'),
        ('Tab5 をつないで書き込む', 'Tab5 を USB-C で PC につなぎ、「書き込む」を押して Tab5 のポートを選びます（2回聞かれたら、どちらも同じポート）。1〜2分で終わります。'),
        ('ニックネームを決める', '初めて起動すると、スプラッシュのあとにニックネームの画面が出ます。決めるまで先に進めません（下の図）。'),
        ('号機を追加する', '「機器」から近くの号機を登録します（5章）。'),
    ]), Spacer(0, 6), pic(nickname(), '初回起動のニックネーム画面（イメージ）'),
        marks_list([(1, 'ニックネーム：ログを開発者に送るときの名前です。英数字で 2〜20 文字。あとで「設定 → 電源・サポート → ニックネーム」で変えられます。SD のバックアップにも入ります。'),
                    (2, 'OK で決定。キーボードは英語表示です。')])])
    c('公式アプリとは同時につながりません', 'BLUETTI 公式アプリの Bluetooth 接続を解除し、アプリを終了してから Tab5 で登録してください。')

    h('4. メイン画面の見方', 150 * mm)
    raw(lambda: [pic(dashboard(), '図はイメージです（数値は例）。'),
                 marks_list([(1, '号機：表示する号機を切り替えます。押すと「全号機」の一覧。下の 統計 / 設定 / ライト / 機器 で各画面へ。'),
                             (2, '号機の番号・機種名・残量・状態（充電 / 放電 / 待機）。'),
                             (3, '満充電まで / 残り：あと何時間か（大きい数字）。'),
                             (4, '残量（Wh）・入力と出力（W）・温度。'),
                             (5, '中段：タップで 直近1時間 → 累計 → … と切り替え。セル表示から「セル >」でセル電圧の画面へ。'),
                             (6, 'AC / DC / LED のボタン。押すと切り替わり、本体の状態は数秒で反映されます。'),
                             (7, 'ステータスバー：時刻・日付と曜日・外気温（天気予報）・Wi-Fi・Tab5 の電池・接続数。'
                                 '「B ●●○…」は Tab5 でつないでいる台数（●がつながっている数）。CoreS3 をつなぐと「B 2/8  S 1/5」の数字になります。'
                                 '左右にスライドで明るさ、指を止めて押し続けるとスクリーンショット。')])])

    h('5. 号機を追加する（機器）', 120 * mm)
    raw(lambda: [pic(device()),
                 marks_list([(1, '近くの号機：追加したい行の「+ 追加」を押します。'),
                             (2, '再検索：一覧を消して探し直します。'),
                             (3, '登録済みの号機。押すと号機の設定（6章）。「使用中?」と出たら、ほかの機器（純正 Display1・公式アプリなど）がつかんでいます（15章）。')])])
    c('パスワードを設定している号機', '本体に Bluetooth パスワードを設定している場合は、追加した直後にパスワードの入力画面が出ます。全部の号機に同じパスワードを使っているなら、「設定 → BLUETTI → 号機のパスワード」に一度入れておくと聞かれなくなります。')

    h('6. 号機の設定', 150 * mm)
    raw(lambda: [pic(slot()),
                 marks_list([(1, '定格容量：残り時間の計算に使います。ふつうは機種から自動で入ります。タップで数字を入力できます。'),
                             (2, '「手動設定中」：数字を入れたときだけ出ます。自動に戻すには、数字キーの画面で「自動」を押します。'),
                             (3, '拡張バッテリー：自動で検出して足します（押さなくて大丈夫）。手で入れることもできます。'),
                             (4, 'AC / DC をオンにしたときの待機電力（W）。残り時間の計算に使います。'),
                             (5, '再接続：つなぎ直します。'),
                             (6, '削除：この号機の登録を消します。'),
                             (7, 'BT パスワード：号機の Bluetooth パスワードの設定・変更（BLUETTI アプリと共通）。'),
                             (8, '充電の設定：充電上限・放電下限・充電モードなど（AORA 機種、14章）。')])])

    h('7. 全号機を見る', 120 * mm)
    raw(lambda: [pic(overview()),
                 marks_list([(1, '1ページに4台。< > か左右のスライドでページ送り。'),
                             (2, 'カードを押すと、その号機のメイン画面へ。'),
                             (3, 'AC / DC をここから直接切り替えられます。')])])

    h('8. 統計のグラフ', 150 * mm)
    raw(lambda: [pic(stats()),
                 marks_list([(1, '24H（1日を時間ごと）/ 日（1か月を日ごと）/ 月（1年を月ごと）。'),
                             (2, 'グラフの左右の端をタップ：前・次の期間へ（長押しで5つ）。まん中のグラフに「<」「>」が出ます。'),
                             (3, 'グラフのまん中をタップ：そのグラフだけを大きく表示（下の図）。')]),
                 Spacer(0, 6), pic(stats(True), '1枚表示：縦軸に目盛りが付きます。'),
                 marks_list([(1, '縦軸の目盛り（上・まん中・0）。'),
                             (2, '1枚表示でも、左右の端でページを送れます。'),
                             (3, '「3つのグラフ」で元に戻ります。')])])
    p('記録は microSD カードの1分ごとの記録（CSV）から作ります。カードがないとグラフは出ません。')

    h('9. 設定', 120 * mm)
    raw(lambda: [pic(settings(), '項目ごとに分かれています。行をタップすると中の一覧が開きます。'),
                 marks_list([(1, 'Wi-Fi・テザリング・Siri（10章）。右は今の IP。'),
                             (2, '明るさ・音量・画面オフ・画面の色（9-2）・明るさの切り替え（9-3）。'),
                             (3, '診断とログなど。この下に「ファームウェア更新」と「言語」（日本語 / English）があります。')])])
    t(['見出し', '中の行'], [
        ['画面と音', '画面の明るさ / 操作音の音量 / 画面オフ / タッチの感度 / 画面の色 / 明るさの切り替え'],
        ['ネットワーク', 'Wi-Fi・テザリング（自宅の Wi-Fi / スマホの Wi-Fi / Wi-Fi の切り替え / ハンズフリーと Siri）/ 速度テスト / この Tab5 の番号 / Siri / Web'],
        ['BLUETTI', '号機のパスワード / USB ドングルでの接続 / CoreS3 サブユニット'],
        ['時計と保存', '時計 / 外気温（郵便番号で天気から）/ SD カード（ファイルの一覧・閲覧・削除、16章）/ 今すぐ保存 / 元に戻す（長押し）'],
        ['電源・サポート', 'Tab5 の充電（長押しで切替）/ 省電力 / ニックネーム / 診断とログ'],
    ], [30, 144])

    h('9-2. 画面の色', 150 * mm)
    t(['画面の色', '見た目', 'おすすめ'], [
        ['標準', '暗い背景に水色・緑の文字（サイバー調）', '夜・暗い部屋'],
        ['くっきり文字', '暗い背景のまま、灰色の文字や枠を明るく', '明るい部屋'],
        ['白背景', '白い背景に暗い文字。左のタブと AC / DC / LED は色つきのボタンに白い文字', '昼間・窓辺'],
    ], [30, 92, 52])
    raw(lambda: [pic(dashboard_light(), '白背景のメイン画面')])
    p('「設定 → 画面と音 → 画面の色」をタップするたびに 標準 → くっきり文字 → 白背景 と切り替わります。周りが暗くなると、自動で暗い背景・暗めの明るさに切り替わります（9-3）。')
    p('「設定 → 画面と音 → タッチの感度」をタップするたびに 標準 → 低め → もっと低く と切り替わります。指がかすったりコードが当たったりして反応してしまうときは「低め」にしてください（短く触れただけでは反応しなくなります）。')

    h('9-3. 明るさの切り替え（自動）')
    p('Tab5 のカメラを明るさセンサーとして使い、周りが暗くなると画面を自動で暗い背景・暗めの明るさに切り替えます。写真や動画は撮りません。「設定 → 画面と音 → 明るさの切り替え」で区切りの値を決めます。')
    raw(lambda: [pic(alsth(), '明るさの切り替え画面')])
    t(['番号', '項目', '内容'], [
        ['1', 'いま', 'カメラで測った今の明るさ（0〜255）。暗い / 明るい のどちらと判断しているか。'],
        ['2', '色：この値以下で暗い背景', 'この値以下になると暗い背景（標準）に切り替え。白背景やくっきり文字を選んでいても、暗いときは標準になります。'],
        ['3', '明るさ：この値以下で暗く', 'この値以下になると 4 の明るさに。値 +40 でいちばん明るくなります。'],
        ['4', '暗いときの画面の明るさ', '暗いときに使う画面の明るさ。'],
    ], [14, 56, 104])
    b(['どちらも、値 +10 まで明るくなると元に戻ります（行ったり来たりしないため）。',
       '0 にすると、その切り替えはしません。',
       'カメラを指で隠すと、暗いときの値が分かります。区切りを決める目安にしてください。'])

    h('10. Wi-Fi と Siri')
    b(['「設定 → ネットワーク → Wi-Fi・テザリング」で「自宅の Wi-Fi」か「スマホの Wi-Fi」を開くと、近くのネットワークが自動で出ます。選んでパスワードを入れて「接続」。つながるとステータスバーに IP が出ます。',
       '同じ Wi-Fi のスマホ・PC で http://bluetti.local/（開かなければ IP）を開くと、操作・設定・統計・SD のページが使えます。',
       'Siri：「設定 → ネットワーク → Siri / Web」の QR を iPhone のカメラで読み、ショートカット「電源」を追加します。'])
    t(['「Hey Siri、電源」のあとに話す言葉', '動作'], [
        ['「1号機」〜「13号機」', '表示する号機を切り替え'],
        ['「次の号機」', '次の号機へ'],
        ['「残量」', '表示中の号機の残量などを読み上げ'],
        ['「AC オン」「AC オフ」', '表示中の号機の AC を切り替え'],
        ['「DC オン」「DC オフ」', '表示中の号機の DC を切り替え（DC オフは確認なし）'],
        ['「明るさ0」〜「明るさ10」/「点灯」「消灯」', '外部ライトの明るさ（Grove MOSFET 接続時）'],
    ], [70, 104])

    h('10-2. iPhone のテザリングを触らずに起こす（ハンズフリー）', 150 * mm)
    p('USB の Bluetooth ドングルを Tab5 の USB-A に挿すと、Tab5 が Bluetooth のハンズフリー機器として iPhone の Siri を呼び、「インターネット共有をオンにして」と無音で頼みます。iPhone はロックしたままで構いません。')
    raw(lambda: [pic(handsfree(), '「設定 → ネットワーク → Wi-Fi・テザリング → ハンズフリーと Siri」'),
                 marks_list([(1, 'この機能全体のオン・オフ。オンにすると BT テザリングは使いません。'),
                             (2, 'iPhone の「設定 → Bluetooth」を開いたまま「ペアリング」を押し、Tab5 の一覧で iPhone を選びます。番号が同じなら両方で「はい」。前に Tab5 を登録していたら、先に iPhone 側で登録を解除します。'),
                             (3, 'ネットがなくなって 15〜25 秒たつと自動で頼みます。通話中は頼みません。'),
                             (4, '自宅の Wi-Fi に 1 分つながったら「オフにして」と頼みます。そのあと本当に切れたかを確かめ、まだオンなら最大 3 回頼み直します。'),
                             (5, '今すぐ頼むボタン。下に「共有をオフ」もあります。')])])
    b(['先に「スマホの Wi-Fi」に iPhone の Wi-Fi とパスワードを登録しておきます。',
       'iPhone の Siri を、ロック中でも使えるようにしておきます。',
       '外出中に自分で共有をオフにしても、(3) がオンなら Tab5 がまたオンにします。',
       'iPhone の共有にほかの機器もつないでいると、(4) でオフになったとき一緒に切れます。',
       'ドングルはエレコム LBT-UAN06C2 で確認しています。自動のオン・オフは試験中の機能です。'])

    h('11. 新しい版に更新する', 150 * mm)
    raw(lambda: [pic(firmware()),
                 marks_list([(1, '確認：新しい版があるか確かめます（Wi-Fi が必要）。新しい版があるとサイドバーの「設定」に印が付きます。'),
                             (2, '今すぐ更新：書き込んで自動で再起動します。登録した号機と設定はそのまま。'),
                             (3, 'ベータ版へ：テスター向けの検証版に切り替えます（合言葉が必要）。'),
                             (4, 'C6 無線チップ：Tab5 の無線チップを 5台用に書き換える画面（12章）。')])])
    c('更新できないとき', '「no connection」と出たら、いったん電源を入れ直し、ほかの画面を開かずにすぐ更新してください。それでもだめなら PC の書き込みページで書き直します（設定は残ります）。')

    h('12. 台数を増やす', 150 * mm)
    p('① Tab5 だけで5台にする（C6 無線チップ）')
    raw(lambda: [pic(c6radio()),
                 marks_list([(1, '確認：書き込める版を確かめます（Wi-Fi が必要）。'),
                             (2, '書き込み：確認画面で「書き込む」。終わると自動で再起動します（数分）。途中で電源を切らないでください。'),
                             (3, '書き込み後はステータスバーの ● が 5個になります。'),
                             (4, '標準版（3台）：買ったときと同じ3台の設定に戻します。')])])
    c('8台版について', '以前配っていた8台版（2.13.80）は、C6のWi-Fi用のメモリが足りなくなり、本体の更新がとても遅くなる（1秒に十数KB）ため配布をやめました。入れている人は、この画面で2.13.50を書き込んでください。')
    p('② CoreS3 子機でさらに5台（最大10台）')
    raw(lambda: [cores3(), Spacer(0, 4)])
    b(['M5Stack CoreS3 を、Tab5 の USB-A 端子にデータ通信対応の USB A-C ケーブルでつなぎます。',
       'Tab5 を Wi-Fi につなぎ、「設定 → BLUETTI → CoreS3 サブユニット」→ 書き込み。「完了。サブユニットは動いています。」で終わり（PC 不要）。',
       '以後、号機は自動で Tab5 と CoreS3 に振り分けられます。'])

    h('13. 不具合を開発者に知らせる（ログ）', 150 * mm)
    raw(lambda: [pic(diag(), '「設定 → 電源・サポート → 診断とログ」'),
                 marks_list([(1, '今すぐログを送る：ログをまとめた ZIP を、ニックネーム付きで開発者の Discord に送ります（Wi-Fi が必要）。'),
                             (2, '異常な再起動のあと自動で送る：落ちた・固まった・電圧が下がったときだけ、次に Wi-Fi につながったときに1回送ります。'),
                             (3, 'ログをまとめて ZIP で：QR を出して、スマホに ZIP を保存します（下の図）。LINE などで送れます。')]),
                 Spacer(0, 6), pic(logqr()),
                 marks_list([(1, 'スマホのカメラで読むと ZIP がダウンロードされます。'),
                             (2, '手順。スマホは Tab5 と同じ Wi-Fi に。')])])
    p('ZIP には、起動・操作の履歴、接続ログ、近くの機器の一覧、直近3日分の記録が入ります。Wi-Fi のパスワードは入りません。詳しくは「ログの取り方ガイド」を見てください。')

    h('14. 充電・放電の詳細設定（AORA 機種）')
    t(['項目', '内容'], [
        ['充電の上限', '充電を止める残量。電池を長持ちさせたいときに下げます。'],
        ['放電の下限', '出力を止める残量。使い切りすぎを防ぎます。'],
        ['充電モード', '標準 / 静音（静か・遅め）/ ターボ（最速）'],
        ['パワーリフティング', '定格を超える負荷に一時的に対応する機能'],
        ['号機の画面オフ', 'ポータブル電源本体の画面が消えるまでの時間'],
        ['エコ設定', '無負荷が続いたら AC / DC を自動で切る（しきい値 W と時間）'],
    ], [40, 134])
    p('号機の設定（6章）の「充電の設定 >」から開きます。対応していない機種では出ません。')

    h('15. 困ったとき')
    t(['こんなとき', 'やること'], [
        ['号機が「近くの号機」に出ない', '公式アプリの接続を解除する。号機を Tab5 に近づけて「再検索」。'],
        ['「使用中?」と出てつながらない', 'ほかの機器（純正 Display1・公式アプリなど）がつかんでいます。号機の電源ボタンを長押しして入れ直すとつながります。'],
        ['接続中のまま', '数十秒待つ（自動でやり直します）。直らなければ号機の電源を入れ直す。'],
        ['4台目からつながらない', 'C6 無線チップを書き換えたか、ステータスバーの ● の数で確認。'],
        ['更新で「no connection」', '電源を入れ直し、ほかの画面を開かずにすぐ更新。だめなら PC から書き直し。'],
        ['起動の途中で止まった', '45秒ほどで自動で無線チップを入れ直して再起動します。直らなければ電源の長押しで切って入れ直す。'],
        ['Siri が「接続できません」', 'ステータスバーに IP が出ているか確認し、ショートカットの URL の bluetti.local をその IP に変えて試す。'],
        ['登録した号機を消したい', '号機の設定（6章）で「削除」。'],
        ['本体の更新がとても遅い', 'C6 が 8台版（2.13.80）なら、「C6 無線チップ」で 2.13.50 を書き込む（12章）。'],
    ], [52, 122])

    h('16. SD カード')
    b(['microSD カードを挿すと、設定を自動でバックアップし、1分ごとの記録（CSV）を残します。焼き直しても設定は自動で戻ります。',
       '「設定 → 時計と保存 → SD カード」でファイルの一覧が見られます。フォルダはタップで中へ、「戻る」で1つ上へ。',
       'ファイルをタップすると中身を表示（先頭 / 末尾を切り替え）。CSV は表で出ます。',
       'ファイルは「削除（長押し）」で、フォルダは中の「このフォルダを削除」の長押しで消せます。元には戻せません。',
       'SETTINGS.BAK（設定のバックアップ）には Wi-Fi のパスワードが入っています。人には送らないでください。'])

    h('17. 注意事項とクレジット')
    b(['このプログラムは非公式のものです。BLUETTI 社・M5Stack 社とは関係ありません。使用は自己責任でお願いします。',
       '電力量・残量・残り時間は、数秒ごとの読み取りから計算した目安です。',
       '電池（NP-F550）の動作温度は 0〜40℃。夏の車内などに放置しないでください。',
       '通信・暗号・レジスタの扱いは CoreS3 版からの移植（元は nicpottier/bluetti-esp32-controller、MIT）。画面は espp の Tab5 BSP と LVGL、BLE は NimBLE、Wi-Fi は esp-hosted。',
       '画面のフォント：Montserrat と M PLUS 1p（どちらも SIL Open Font License）。'])
    p('寄付・サポート：日本国内の方は PayPay で送れます。PayPay アプリで「送る」→ PayPay ID「xcygnus7641」。使っていただくだけでも大歓迎です。')
    return B


_ORIG_RENDER = G.render_blocks


def render(blocks):
    flow = []
    for bl in blocks:
        if bl[0] == 'raw':
            flow.extend(bl[1]())
        elif bl[0] == 'h' and len(bl) > 2 and bl[2]:
            from reportlab.platypus import CondPageBreak
            flow.append(CondPageBreak(bl[2]))
            flow.extend(_ORIG_RENDER([bl[:2]]))
        else:
            flow.extend(_ORIG_RENDER([bl]))
    return flow


def main():
    out = sys.argv[1] if len(sys.argv) > 1 and sys.argv[1].endswith('.pdf') else os.path.join(G.ROOT, 'BLUETTI-Tab5-easy-guide.pdf')
    blocks = body()
    orig = G.render_blocks
    G.render_blocks = render  # build_guide renders the body through this
    try:
        G.build_guide(out, 'かんたんガイド（画面つき）', 'かんたんガイド',
                      '画面の図を見ながら、書き込みから号機の登録・操作・統計・更新・ログの送り方まで、順に説明します。',
                      [('p', 'プログラムの知識はいりません。最初の書き込みだけ PC（Chrome / Edge）を使います。'),
                       ('c', '図について', '図は実際の画面の配置どおりに描いたイメージです。数値は例です。オレンジの番号は、図の下の説明と対応しています。')],
                      FW_VER + ' ／ 非公式ツールです。BLUETTI 社・M5Stack 社とは関係ありません。',
                      blocks)
    finally:
        G.render_blocks = orig


# =========================================================================
#  LOG GUIDE (with pictures)
# =========================================================================
def log_body():
    B = []
    def h(t, need=0): B.append(('h', t, need))
    def p(t): B.append(('p', t))
    def b(l): B.append(('b', l))
    def c(t, x): B.append(('c', t, x))
    def t(hd, rows, w): B.append(('t', hd, rows, w))
    def raw(f): B.append(('raw', f))

    h('1. このガイドでできること')
    b(['不具合が起きたとき、Tab5 の記録（ログ）をまとめて開発者に送れます。PC も開発ツールもいりません。',
       '送り方は2つ：Tab5 から開発者の Discord へ直接送る方法と、スマホに ZIP を保存して LINE などで送る方法です。',
       'まだ対応していない機種の調査（レジスタ調査）に協力していただくときの手順も載せています。'])

    h('2. 用意するもの')
    t(['もの', 'ポイント'], [
        ['microSD カード', '32GB 以下・FAT32。記録はここに残ります。ないと、ほとんどの記録が残りません。'],
        ['Wi-Fi', '送るときだけ。自宅の Wi-Fi や iPhone のテザリングで大丈夫です。'],
        ['ニックネーム', '初めての起動で決めたもの。誰のログか分かるように使います（「設定 → 電源・サポート → ニックネーム」で確認・変更）。'],
    ], [36, 138])

    h('3. いちばん簡単：Tab5 から送る（Discord）', 150 * mm)
    raw(lambda: [steps([
        ('Wi-Fi につなぐ', 'ステータスバーに「WiFi 192.168…」と出ていれば OK。'),
        ('「設定 → 電源・サポート → 診断とログ」を開く', '設定の一覧のいちばん下のほうにあります。'),
        ('「今すぐログを送る」を押す', '表示が「送信中...」→「送りました（○ KB）」に変わったら完了です。'),
        ('起きたことを伝える', '開発者に「何時ごろ、何をしたら、どうなったか」を一言知らせてください。'),
    ]), Spacer(0, 6), pic(diag()),
        marks_list([(1, '今すぐログを送る。ニックネームが未設定なら、先にその画面が開きます。'),
                    (2, 'オンにしておくと、落ちた・固まった・電圧が下がったあとの起動で、Wi-Fi につながったときに自動で1回送ります。'),
                    (3, 'スマホに ZIP を保存する方法（4章）。')])])
    c('送ったものはどこへ行く？', '開発者の Discord のログ用チャンネルに、ニックネーム・版・登録している号機・送った理由と一緒に ZIP が届きます。ほかの人には見えません。')

    h('4. スマホに ZIP を保存して送る', 150 * mm)
    raw(lambda: [pic(logqr()),
                 marks_list([(1, 'スマホのカメラで QR を読むと、「displayplus-日付.zip」がダウンロードされます。'),
                             (2, 'スマホは Tab5 と同じ Wi-Fi につないでおきます。')]),
                 steps([('ZIP を開いて確かめる（任意）', 'iPhone はファイル App、Android はファイル管理アプリで中身が見られます。'),
                        ('LINE で送る', '保存した ZIP を共有 → LINE → 開発者とのトークを選びます。'),
                        ('QR が読めないとき', '同じ Wi-Fi の PC のブラウザで、図の下に出ているアドレス（http://…/logs.zip）を開いても保存できます。')])])

    h('5. ZIP の中身')
    t(['ファイル', '中身'], [
        ['CONNLOG.TXT', 'いちばん新しい Bluetooth の接続の記録。どこでつながらなかったかが分かります。'],
        ['NEARBY.TXT', '登録している号機（つながっているか・残量・機種）と、近くに聞こえている機器の一覧（電波の強さ・ほかの機器が使用中か）。'],
        ['BOOT.TXT', '起動した時刻と、再起動の理由（7章）。'],
        ['EVENTS.TXT', 'AC / DC / ライトの操作と、接続・切断の履歴（8章）。'],
        ['直近3日の YYYYMMDD.CSV', '1分ごとの残量・入出力などの記録（9章）。'],
        ['OBDLOG / REGDUMP / FLOG', '取っていれば入ります（調査用）。'],
    ], [44, 130])
    c('入らないもの', '設定のバックアップ（SETTINGS.BAK）は入りません。Wi-Fi のパスワードが書かれているためです。スクリーンショットも大きいので入りません。')

    h('6. 調査を頼まれたとき（レジスタ調査など）', 150 * mm)
    raw(lambda: [pic(diag2(), '「設定 → 電源・サポート → 診断とログ」の下のほう'),
                 marks_list([(1, 'レジスタ調査：号機の中の値を読むだけで調べます（設定は変えません）。押すと始まり、もう一度押すと止まります。全体調査は全部を調べるので時間がかかります。'),
                             (2, '右に保存先のファイル名（号機の番号つき）。'),
                             (3, 'フレームログ：開始してから「再接続」を押すと、号機がつないだときに送ってくる報告を記録します。'),
                             (4, '対象の号機は、いちばん上の行をタップして切り替えます。'),
                             (5, '同じ Wi-Fi のスマホ・PC で開くと、SD のファイルを1つずつダウンロードできます。')])])
    c('調査中の注意', '終わるまで AC / DC などのボタンに触れないでください。同じ号機で取り直すとファイルは上書きされます。操作の前後を比べるときは、1回ごとに保存してください。')

    h('7. 再起動の理由（BOOT.TXT）')
    t(['reason=', '意味'], [
        ['POWERON', '電源が入った、または電源が一度完全に切れた'],
        ['BROWNOUT', '電源の電圧が一瞬下がった'],
        ['PANIC', 'プログラムの異常で止まった'],
        ['INT_WDT / TASK_WDT / WDT', 'プログラムが固まり、自動で再起動した'],
        ['SW', '更新・復元・起動の見張り役など、プログラムが自分で再起動した'],
        ['EXT / USB', 'リセットボタンや USB からのリセット'],
    ], [52, 122])
    p('PANIC・WDT・BROWNOUT のときは、「異常な再起動のあと自動で送る」がオンなら自動で開発者に届きます。')

    h('8. 操作の履歴（EVENTS.TXT）')
    t(['行の例', '意味'], [
        ['No.1 connected AORA300 AC ON DC OFF', '1号機がつながった。そのときの AC / DC。'],
        ['No.1 AC OFF request (screen)', 'Tab5 の画面から AC オフを指示した。'],
        ['No.1 AC is OFF', '号機が実際に AC オフになった。'],
        ['No.1 DC is ON (station)', 'Tab5 以外（本体ボタンや公式アプリ）で DC がオンになった。'],
        ['No.2 disconnected', '2号機の接続が切れた。'],
    ], [70, 104])
    p('操作元：screen＝Tab5 の画面、web＝ブラウザ、Siri＝Siri、station＝Tab5 以外。request のあとに is ON / is OFF が続かなければ、その操作は効かなかったことを示します。')

    h('9. 1分ごとの記録（CSV）')
    t(['列', '中身'], [
        ['time / unit / model', '時刻、号機番号、機種名'],
        ['soc', '残量（%）'],
        ['ac_in / dc_in / ac_out / dc_out', 'AC・DC の入力と出力（W）'],
        ['pack_v / pack_a', '電池の電圧（V）と電流（A）'],
        ['temp_c / rem_wh', '電池温度（℃）、残り電力量（Wh）'],
    ], [62, 112])
    p('Tab5 の「設定 → 時計と保存 → SD カード」で CSV を開くと、表で見られます。PC なら Excel で開けます。')

    h('10. 送るときに添えてほしいこと')
    b(['ポータブル電源の機種名（本体の表記どおり）と、Tab5 に出ている機種名。',
       '起きた時刻と、その直前に何をしたか。',
       'そのときの状態（AC / DC のオン・オフ、充電中か、残量、つないでいた機器）。',
       '本体やアプリに出ていた値（残量 %、入出力 W など）。'])

    h('11. 困ったとき')
    t(['こんなとき', 'やること'], [
        ['「Discord につながりません」', 'Wi-Fi がネットにつながっているか確認（スマホで別のサイトが開くか）。もう一度押す。'],
        ['「先にニックネームを設定してください」', '「設定 → 電源・サポート → ニックネーム」で決めてから送ります。'],
        ['「Wi-Fi を待っています」のまま', 'Wi-Fi につなぐと自動で送ります。'],
        ['QR を読んでも保存できない', 'スマホと Tab5 が同じ Wi-Fi か確認。だめなら PC のブラウザでアドレスを開く。'],
        ['レジスタ調査でエラー音', 'SD カードが入っているか、その号機がつながっているか確認。'],
    ], [56, 118])

    h('12. 注意事項')
    b(['ログに Wi-Fi のパスワードは入りません。SETTINGS.BAK は人に送らないでください。',
       'レジスタ調査は読み取り専用です。ポータブル電源の設定は変わりません。',
       'このプログラムは非公式のものです。BLUETTI 社・M5Stack 社とは関係ありません。'])
    return B


def main_log():
    out = os.path.join(G.ROOT, 'BLUETTI-Tab5-log-guide.pdf')
    orig = G.render_blocks
    G.render_blocks = render
    try:
        G.build_guide(out, 'ログの取り方ガイド（画面つき）', 'ログの取り方ガイド',
                      '不具合が起きたとき、記録（ログ）をまとめて開発者に送る方法を、画面の図で説明します。ボタンを押すだけで送れます。',
                      [('p', '対象：Display Plus（Tab5 版）を使っていて、不具合を開発者に知らせたい方。書き込みと基本の使い方は「かんたんガイド」を見てください。')],
                      FW_VER + ' 以降 ／ 非公式ツールです。BLUETTI 社・M5Stack 社とは関係ありません。',
                      log_body())
    finally:
        G.render_blocks = orig


if __name__ == '__main__':
    main()
    main_log()
