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

FW_VER = "fw 2027-01-01.194247（リリース版）"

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

    def text(self, x, y, t, size, col, anchor='start', font='Helvetica'):
        # y is the top of the text, like LVGL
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
    def status(self, right='B 4/8   S 5/5'):
        self.rect(0, 0, 1280, 52, '#0f2a3a', None, r=0)
        self.text(24, 12, '18 Dec 2026  22:10', 26, SKY)
        self.text(560, 12, 'WiFi 192.168.10.103', 26, CYAN)
        self.text(1256, 12, 'BAT 100%   ' + right, 26, SKY, 'end')

    def sidebar(self, unit=1, active=None):
        self.rect(0, 52, 210, 668, SIDE, '#223A49', r=0)
        self.rect(16, 70, 178, 112, '#082630', CYAN, sw=2)
        self.text(34, 82, str(unit), 48, CYAN)
        self.text(74, 104, 'UNIT', 28, CYAN)
        self.text(154, 104, '>', 28, CYAN)
        for i, n in enumerate(['STATS', 'SETUP', 'LIGHT', 'DEVICE']):
            col = CYAN if n == active else '#7FA0B2'
            self.rect(16, 216 + i * 124, 178, 104, NAVBG, CYAN if n == active else '#2B4150')
            self.text(105, 216 + i * 124 + 38, n, 28, col, 'middle')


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


def photo(name, width, caption=None):
    from reportlab.platypus import Image
    from reportlab.lib.utils import ImageReader
    f = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'docs', name)
    w, h = ImageReader(f).getSize()
    out = [Image(f, width * mm, width * mm * h / w)]
    if caption:
        out.append(Paragraph(G.esc(caption), G.S['foot']))
    return KeepTogether(out + [Spacer(0, 6)]) if caption else out[0]


def photo2(a, b, caption):
    t = Table([[photo(a, 84), photo(b, 84)]], colWidths=[G.CONTENT_W / 2] * 2)
    t.setStyle(TableStyle([('VALIGN', (0, 0), (-1, -1), 'TOP'), ('LEFTPADDING', (0, 0), (-1, -1), 0), ('RIGHTPADDING', (0, 0), (-1, -1), 4)]))
    return KeepTogether([t, Paragraph(G.esc(caption), G.S['foot']), Spacer(0, 6)])


# =========================================================================
#  pictures
# =========================================================================
def dashboard():
    sc = Screen()
    sc.status()
    sc.sidebar(1)
    sc.text(250, 70, 'Unit 1 - AORA300', 48, LIGHT)
    sc.text(250, 140, '85%', 48, GREEN)
    sc.text(420, 140, 'CHARGING', 48, GREEN)
    sc.text(1250, 140, 'FULL 2h 10m', 48, SKY, 'end')
    tiles = [('AC IN', '430 W'), ('DC IN', '0 W'), ('BATT', '52.1 V'),
             ('AC OUT', '65 W'), ('DC OUT', '12 W'), ('TEMP', '23 C')]
    for i, (k, v) in enumerate(tiles):
        x, y = 250 + (i % 3) * 336, 210 + (i // 3) * 82
        sc.rect(x, y, 320, 72, TILE, TILE_BD)
        sc.text(x + 16, y + 10, k, 20, DIM)
        sc.text(x + 304, y + 28, v, 34, LIGHT, 'end')
    sc.rect(250, 380, 1000, 150, '#0c141b', TILE_BD)
    sc.text(270, 396, 'HOUR', 28, CYAN)
    sc.text(270, 446, 'IN 1.2 kWh   OUT 0.3 kWh   LEFT 2.4 kWh', 30, LIGHT)
    sc.btn(1070, 392, 170, 52, 'CELL >', CYAN, 24, '#0A1A14')
    for i, (t, on) in enumerate([('AC  ON', True), ('DC  OFF', False), ('LED  OFF', False)]):
        x = 250 + i * 336
        sc.rect(x, 560, 320, 130, '#06261B' if on else TILE, GREEN if on else TILE_BD, sw=2)
        sc.text(x + 160, 605, t, 40, GREEN if on else DIM, 'middle')
    sc.mark(200, 74, 1); sc.mark(232, 96, 2); sc.mark(1262, 120, 3)
    sc.mark(232, 246, 4); sc.mark(232, 455, 5); sc.mark(232, 625, 6); sc.mark(530, 26, 7)
    return sc


def overview():
    sc = Screen()
    sc.status()
    sc.sidebar(1)
    sc.text(250, 66, 'ALL UNITS', 44, CYAN)
    sc.btn(1020, 60, 72, 54, '<', CYAN, 28)
    sc.text(1110, 70, '1/4', 28, LIGHT)
    sc.btn(1172, 60, 72, 54, '>', CYAN, 28)
    cards = [('Unit 1  AORA30mini', '80%', 'T5'), ('Unit 2  AORA10', '63%', 'T5'),
             ('Unit 3  AORA30V2', '56%', 'T5'), ('Unit 4  AORA100mini', '65%', 'T5')]
    for k, (t, soc, via) in enumerate(cards):
        x, y = 250 + (k % 2) * 517, 128 + (k // 2) * 294
        sc.rect(x, y, 497, 274, TILE, CYAN if k == 0 else TILE_BD, sw=2 if k == 0 else 1)
        sc.text(x + 24, y + 20, t, 28, LIGHT)
        sc.text(x + 473, y + 28, via, 16, DIM, 'end')
        sc.text(x + 24, y + 80, soc, 48, LIGHT)
        sc.btn(x + 24, y + 190, 140, 58, 'AC', GREEN, 26, '#0E2A1C')
        sc.btn(x + 180, y + 190, 140, 58, 'DC', DIM, 26, TILE)
    sc.mark(1004, 87, 1); sc.mark(232, 160, 2); sc.mark(450, 348, 3)
    return sc


def device():
    sc = Screen()
    sc.status()
    sc.sidebar(1, 'DEVICE')
    sc.text(250, 56, 'DEVICE', 48, CYAN)
    sc.text(250, 118, 'REGISTERED  3 / 13   (scroll for more)', 15, DIM)
    regs = [('Unit 1', 'AORA300', 'CONNECTED', 'SOC 85%', 'Tab5', SKY),
            ('Unit 2', 'AC60P', 'CONNECTED', 'SOC 61%', 'CoreS3', SKY),
            ('Unit 3', '- empty -', '', '', '', DIM)]
    for i, (u, m, st, soc, via, mc) in enumerate(regs):
        y = 140 + i * 129
        sc.rect(250, y, 480, 118, TILE, CYAN if i == 0 else TILE_BD, sw=2 if i == 0 else 1)
        sc.text(270, y + 18, u, 28, LIGHT)
        sc.text(400, y + 18, m, 28, mc)
        if st:
            sc.text(270, y + 64, st, 28, GREEN)
            sc.text(472, y + 64, soc, 28, LIGHT)
            sc.text(714, y + 64, via, 28, SKY if via == 'CoreS3' else LIGHT, 'end')
            sc.text(714, y + 10, 'SETTINGS >', 15, SKY, 'end')
        else:
            sc.text(270, y + 74, 'tap a unit on the right to add it', 15, DIM)
    sc.text(770, 118, 'NEARBY  (tap to register)', 15, DIM)
    sc.btn(966, 108, 136, 46, 'ADD: AUTO', SKY, 15)
    sc.btn(1110, 108, 130, 46, 'RESCAN', CYAN, 15)
    near = [('EB3A', 'AA:BB:CC:11:22:33', 'T5+S3  -62 dBm', False),
            ('Handsfree 1', 'AA:BB:CC:44:55:66', 'S3  -71 dBm', False),
            ('AORA300', 'AA:BB:CC:77:88:99', '-55 dBm', True)]
    for i, (n, mac, rs, reg) in enumerate(near):
        y = 162 + i * 100
        sc.rect(770, y, 470, 88, '#0a1016' if reg else TILE, TILE_BD if reg else CYAN, sw=1 if reg else 2)
        sc.text(788, y + 10, n, 28, DIM if reg else LIGHT)
        sc.text(788, y + 54, mac, 15, DIM)
        sc.text(1222, y + 62, rs, 15, DIM, 'end')
        if reg:
            sc.text(1222, y + 14, 'registered', 15, GREEN, 'end')
        else:
            sc.text(1222, y + 10, '+ ADD', 28, CYAN, 'end')
    sc.btn(250, 668, 200, 50, '< BACK', SKY, 26, '#0C141B', 1)
    sc.btn(470, 668, 420, 50, 'CORES3 2/5        >', GREEN, 26, '#0C141B', 1)
    sc.btn(900, 668, 340, 50, 'AUTO: TAB5 FIRST', SKY, 22, '#0C141B', 1)
    sc.mark(752, 206, 1); sc.mark(950, 131, 2); sc.mark(1258, 131, 3)
    sc.mark(740, 270, 4); sc.mark(470, 693, 5); sc.mark(1240, 693, 6)
    return sc


def slot():
    sc = Screen()
    sc.status()
    sc.sidebar(4, 'DEVICE')
    sc.text(250, 56, 'Unit 4  -  AORA100mini', 48, CYAN)
    sc.text(250, 126, 'RATED CAPACITY (AUTO = model default)', 22, DIM)
    sc.rect(250, 158, 400, 80, TILE, CYAN, sw=2)
    sc.text(450, 184, '1005 Wh  >', 28, LIGHT, 'middle')
    sc.btn(670, 158, 150, 80, 'AUTO', DIM, 28, '#0C141B')
    sc.text(840, 126, 'EXP BATTERY (0 = none)', 22, DIM)
    sc.rect(840, 158, 300, 80, TILE, CYAN, sw=2)
    sc.text(990, 184, '0 Wh  >', 28, LIGHT, 'middle')
    for y, t, v in ((258, 'AC STANDBY POWER', '12 W'), (386, 'DC STANDBY POWER', '3 W')):
        sc.text(250, y, t, 22, DIM)
        sc.btn(250, y + 34, 80, 64, '-', CYAN, 32)
        sc.text(420, y + 50, v, 30, LIGHT, 'middle')
        sc.btn(510, y + 34, 80, 64, '+', CYAN, 32)
    sc.btn(840, 402, 300, 56, 'LINK: AUTO', CYAN, 26, '#0C141B')
    sc.text(840, 464, 'now via Tab5', 15, DIM)
    sc.btn(250, 520, 240, 70, 'RELINK', SKY, 28, '#0C141B', 1)
    sc.btn(510, 520, 240, 70, 'FORGET', AMBER, 28, '#0C141B', 1)
    sc.btn(250, 610, 240, 64, '< BACK', SKY, 28, '#0C141B', 1)
    sc.btn(510, 610, 300, 64, 'CHARGE SETTINGS >', CYAN, 22, '#0C141B')
    sc.mark(232, 198, 1); sc.mark(826, 198, 2); sc.mark(1162, 198, 3); sc.mark(620, 324, 4)
    sc.mark(1162, 430, 5); sc.mark(232, 555, 6); sc.mark(770, 555, 7); sc.mark(832, 642, 8)
    return sc


def firmware():
    sc = Screen()
    sc.status()
    sc.sidebar(1, 'SETUP')
    sc.text(250, 56, 'FIRMWARE UPDATE', 48, CYAN)
    sc.text(250, 140, 'Current: 2026-12-29.184914   (release channel)', 28, LIGHT)
    sc.text(250, 210, 'Update available: 2027-01-01.194247', 28, GREEN)
    sc.btn(250, 340, 300, 90, 'CHECK', CYAN, 28, '#0C141B')
    sc.btn(580, 340, 360, 90, 'UPDATE NOW', GREEN, 28, '#06261B')
    sc.text(250, 470, 'Downloads the new firmware, saves it to the SD card, then restarts into', 15, DIM)
    sc.text(250, 496, 'the updater, which writes it and boots the new version. Settings stay.', 15, DIM)
    sc.btn(250, 610, 240, 64, '< BACK', SKY, 28, '#0C141B', 1)
    sc.btn(960, 610, 280, 64, 'C6 RADIO', CYAN, 28, '#0C141B')
    sc.mark(232, 385, 1); sc.mark(958, 385, 2); sc.mark(942, 642, 3); sc.mark(232, 228, 4)
    return sc


def bootselect():
    """The factory updater's boot-select screen (no sidebar/status bar)."""
    sc = Screen()
    sc.text(640, 40, 'Display Plus  Updater', 44, '#33C1FF', 'middle')
    sc.text(640, 104, 'body: ready     SD: yes     update file: BODY.BIN', 30, DIM, 'middle')
    bx = (1280 - 600) / 2
    sc.btn(bx, 150, 600, 118, 'NORMAL BOOT',     GREEN, 40, '#0A3A2A')
    sc.btn(bx, 290, 600, 118, 'UPDATE FROM SD',  SKY,   40, '#12324A')
    sc.btn(bx, 430, 600, 118, 'USB CARD READER', '#b79cff', 40, '#2A2440')
    sc.text(640, 596, 'Normal boot in 12 s', 30, DIM, 'middle')
    sc.mark(bx - 8, 209, 1); sc.mark(bx - 8, 349, 2); sc.mark(bx - 8, 489, 3); sc.mark(430, 604, 4)
    return sc


def c6radio():
    sc = Screen()
    sc.status('B 0/3   S 0/5')
    sc.sidebar(1, 'SETUP')
    sc.text(250, 56, 'C6 RADIO', 48, CYAN)
    sc.text(250, 140, 'Now: 2.13.31   Bluetooth links: 3', 28, LIGHT)
    sc.text(860, 140, 'GitHub: 2.13.84', 28, LIGHT)
    sc.text(250, 205, 'Ready to write 2.13.84.', 28, GREEN)
    sc.btn(250, 300, 170, 90, 'CHECK', CYAN, 28, '#0C141B')
    for x, w, t, c in ((430, 230, '標準版 (3)', SKY), (680, 250, '8台版 (8)', GREEN)):
        sc.rect(x, 300, w, 90, '#0C141B', c, sw=2)
        sc.text(x + w / 2, 331, t, 28, c, 'middle', font=G.FONT)
    for i, t in enumerate(['The C6 chip carries Wi-Fi and Bluetooth. Standard = 3 units, 8-unit = 8.',
                           'Switch between them anytime. Units reconnect after the restart.']):
        sc.text(250, 430 + i * 34, t, 18, DIM)
    sc.btn(250, 610, 240, 64, '< BACK', SKY, 28, '#0C141B', 1)
    sc.mark(232, 345, 1); sc.mark(948, 345, 2); sc.mark(1180, 76, 3); sc.mark(232, 158, 4)
    return sc


def voicesiri():
    """SETTINGS > NETWORK > BTスピーカーとボイスSiri"""
    J = G.FONT
    sc = Screen()
    sc.status()
    sc.sidebar(1, 'SETUP')
    sc.text(250, 56, 'BTスピーカーとボイスSiri', 40, CYAN, font=J)
    rows = [('スピーカー', 'つないだスピーカーの名前', '接続中', GREEN),
            ('「ヘイSiri」の録音', '自分の声で録音します。続きは機械の声が話します', '録音済み', GREEN),
            ('CarPlay中に自動で共有オン', 'Siriに頼めなかったとき、録音をスピーカーから流します', 'オン', GREEN),
            ('今すぐ流す', '録音をBluetoothスピーカーから流します', '', SKY),
            ('音声案内もスピーカーから', '「ACオン」などの声。つながっていないときはTab5から', 'オン', GREEN),
            ('スピーカーを眠らせない', '4分ごとに無音を再生して、電源が切れるのを防ぎます。スピーカーの電池は減ります', '無音 4秒', GREEN)]
    for i, (t, x, v, c) in enumerate(rows):
        y = 118 + i * 98
        sc.rect(250, y, 990, 88, '#0C141B', TILE_BD)
        sc.text(274, y + 12, t, 28, LIGHT, font=J)
        sc.text(274, y + 54, x, 19, '#9DB6C3', font=J)
        if v: sc.text(1200, y + 28, v, 28, c, 'end', font=J)
        sc.mark(232, y + 44, i + 1)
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
 ('AC シリーズ', None, None), ('AC50B', '○', ''), ('AC60', '○', '拡張B80対応（台数で容量）'),
 ('AC60P', '○', '拡張B80P対応（台数で容量）'), ('AC70', '○', ''), ('AC180', '△', 'おそらく対応・未確認'),
 ('AC200L', '○', '拡張B300K対応（パック切替）'), ('AC240', '○', ''),
 ('その他', None, None), ('Apex 300', '○', ''), ('EB3A', '○', 'LED操作OK／CELL画面は非対応'),
 ('FridgePower', '×', '未対応'), ('Handsfree 1', '○', ''), ('Handsfree 2', '○', ''), ('Pioneer Na', '○', ''),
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


class Raw:
    def __init__(self, f): self.f = f


def body():
    B = []
    def h(t, need=0): B.append(('h', t, need))
    def p(t): B.append(('p', t))
    def b(l): B.append(('b', l))
    def c(t, x): B.append(('c', t, x))
    def raw(f): B.append(('raw', f))

    h('1. Display Plus でできること')
    b(['BLUETTI のポータブル電源に Bluetooth で直接つなぎ、残量・入出力・残り時間を大きく表示します。',
       'AC / DC 出力をタッチで切り替えます。Wi-Fi につなぐと Siri やスマホのブラウザからも操作できます。',
       '1台の Tab5 で最大13台まで（標準のままなら3台、無線ファームを8台版にすると8台、CoreS3 子機でさらに5台）。',
       '新しい版は Tab5 だけで更新できます（PC 不要）。'])
    raw(lambda: [Spacer(0, 2), Paragraph('対応機種（○ 対応 ／ △ 未確認 ／ × 非対応）', G.S['body']), model_table(), Spacer(0, 6)])

    h('この版で増えたこと')
    b(['Tapo のプラグや電球を Tab5 から直接操作でき、自動ルールの動作にも使えます。プラグの消費電力（W）と今日の電力量（kWh）を、ルールの条件にもできます（設定 → ネットワーク → TAPO）。',
       'Wi-Fi に「モバイルルーター」を登録できます。自動の順番は、自宅 → モバイルルーター → スマホです。',
       'タッチの反応を、触れる強さで決められます（設定 → 画面と音 → タッチの感度）。一覧のスクロールも滑らかになりました。',
       'Bluetooth スピーカーの音量を Tab5 で見て変えられます。自動で電源が切れるのを防ぐ設定も増えました。',
       'Display Plus Home：iPad やタブレットのブラウザで、全部の号機の残量・入出力・温度、日・月・年のグラフ、セルの電圧を大画面で見て、AC・DC・LED などを操作できます。自動ルールと Tab5 の設定も変えられます。CoreS3 に Display Plus Gate（試作）を書き込むと、外出先からも見られます（見るだけ）。寄付の合計が3,000円以上の方への、お礼の機能です（設定 → ネットワーク → Display Plus Home）。',
       'ログの自動送信：週に1回と、異常な再起動のあとに、ログを開発者（のんちゃん）の Discord へ送ります。はじめて使うときは同意とニックネームが必要です。以前から使っている方は「あとで」を選べて、参加しなくても今までどおり使えます。Wi-Fi の名前とパスワード、天気用の場所、録音した声は送りません。製造番号と Bluetooth のアドレスは、一部を伏せて送ります。',
       '1週間以上インターネットにつながっていないと、接続をお願いする案内が出ます。'])

    h('2. 用意するもの')
    b(['M5Stack Tab5（電池は NP-F550・別売り。USB 給電でも動きます）',
       'データ通信対応の USB-C ケーブルと、Chrome / Edge が使える PC（最初の1回だけ）',
       'microSD カード（必須・32GB 以下・FAT32。設定のバックアップ、記録、ログ、更新に使います。入っていないと、挿すまで案内が出ます）',
       '5台以上つなぐとき：M5Stack CoreS3 と USB A-C ケーブル（9台以上のとき）'])

    h('3. 書き込む（最初の1回）')
    b(['PC の Chrome / Edge で https://xcygnus764.github.io/Bluetti-Tab5/flash-tool.html を開きます。',
       '「通常版 (release)」を選びます（検証版を使う人は、合言葉を入れて「検証版を解除」→「検証版 (beta)」を選択）。',
       'Tab5 を USB-C で PC につなぎ、「接続して書き込む」を押して Tab5 のポートを選びます（選ぶのは最初の1回だけ。2回目からは自動）。',
       '書き込みが終わると、そのまま同じ画面にログが表示されます。1〜2分で完了。2回目からは Wi-Fi などで更新できるので（8章）、PC はいりません。'])
    c('公式アプリとは同時につながりません', 'BLUETTI 公式アプリの Bluetooth 接続を解除し、アプリを終了してから Tab5 で登録してください。')
    c('古い版から乗り換えるとき', '構成が大きく変わる更新です。すでに古い版が入っている Tab5 は、本体の FIRMWARE UPDATE（Wi-Fi 更新）ではなく、必ずこのページから USB で書き込んでください。登録号機や Wi-Fi などの設定は残りますが、ウェイクワード（アイリス）だけは書き込み後にもう一度登録してください。')
    c('はじめて使うとき', 'ログの自動送信への同意と、ニックネームの入力をお願いしています。週に1回と、異常な再起動のあとに送ります。Wi-Fi のパスワードや録音した声は送りません。くわしい内容は、同意の画面で確かめられます。')
    c('書き込み後の最初の画面（選ばなくて OK）', '書き込みが終わって再起動すると、最初の1回だけ「ブート選択画面」（NORMAL BOOT ／ UPDATE FROM SD ／ USB CARD READER の3つのボタン）が出ます。ここは何も選ばなくて大丈夫です。何も押さずに 15 秒たつと、自動で通常起動していつもの画面になります（すぐ進めたいときは緑の NORMAL BOOT を押す）。2回目からの電源オンでは、この画面は出ずに直接いつもの画面になります。この画面は SD カード更新や USB カードリーダーを使うとき（8章）だけ選びます。')

    h('4. メイン画面の見方', 150 * mm)
    raw(lambda: [pic(dashboard(), '図はイメージです（数値は例）。'),
                 marks_list([(1, 'UNIT：表示する号機を切り替えます。押すと全台の一覧（ALL UNITS）。下の STATS / SETUP / LIGHT / DEVICE で各画面へ。'),
                             (2, '号機の番号と機種名。'),
                             (3, '残量・状態（CHARGING / DISCHARGING / IDLE）と、満充電まで（FULL）・使い切るまで（LEFT）の時間。'),
                             (4, '入力・出力の電力（W）や電池の電圧など。'),
                             (5, '中段パネル：タップで HOUR（直近1時間）→ TOTAL → REMAIN と切り替え。CELL > でセル電圧の画面へ。'),
                             (6, 'AC / DC / LED のボタン。押すと切り替わり、本体の状態は数秒で反映されます。'),
                             (7, 'ステータスバー：時刻・Wi-Fi・Tab5 の電池。右の「B 4/8」は Tab5 で 4台接続中（最大8）、「S 5/5」は CoreS3 子機で 5台。左右にスライドすると画面の明るさが変わります。指を動かさずに押し続けると、画面のスクリーンショットを SD カードに保存します（12章）。')])])

    h('5. 号機を追加する（DEVICE 画面）', 150 * mm)
    raw(lambda: [pic(device()),
                 marks_list([(1, 'NEARBY：近くで見つかった BLUETTI。追加したい行の「+ ADD」を押します。右下の T5 / S3 は、Tab5・CoreS3 のどちらに電波が届いているか。'),
                             (2, 'ADD（CoreS3 子機をつないだときだけ表示）：追加する号機を AUTO / TAB5 / CORES3 のどちらでつなぐか、押すたびに切り替え。'),
                             (3, 'RESCAN：一覧を消して探し直します。'),
                             (4, '登録済みの号機。右に「Tab5」「CoreS3」とどちらでつながっているかを表示。押すと号機の設定（6章）。'),
                             (5, 'CoreS3 子機の状態（つながっている台数／最大）。押すと子機の書き込み画面。'),
                             (6, 'AUTO の号機を、Tab5 と CoreS3 のどちらに先につなぐか。')])])
    c('パスワードを設定している号機', '本体に Bluetooth パスワードを設定している場合は、追加した直後にパスワードの入力画面が出ます。')

    h('6. 号機の設定', 150 * mm)
    raw(lambda: [pic(slot()),
                 marks_list([(1, '定格容量（Wh）。残り時間の計算に使います。ふつうは機種から自動で入ります。押すと数字で入力。'),
                             (2, 'AUTO：手で入れた容量を消して、機種の値に戻します。'),
                             (3, '拡張バッテリーの容量（Wh、0＝なし）。対応機種では AUTO SUM で自動合計できます。'),
                             (4, 'AC / DC をオンにしたときの待機電力（W）。残り時間の計算に使います。'),
                             (5, 'LINK：つなぐ側。押すたびに AUTO → TAB5 → CORES3（CoreS3 子機をつないだときだけ表示）。下に今どちらでつながっているか。'),
                             (6, 'RELINK：つなぎ直します。'),
                             (7, 'FORGET：この号機の登録を消します。'),
                             (8, 'CHARGE SETTINGS：充電上限・放電下限などの設定（AORA 機種）。')])])
    p('調査用のボタン（DUMP など）は図では省いています。')

    h('7. 全台を見る（ALL UNITS）', 150 * mm)
    raw(lambda: [pic(overview()),
                 marks_list([(1, '1ページに4台。< > または左右にスライドしてページを送ります（13台で4ページ）。'),
                             (2, 'カードを押すと、その号機のメイン画面へ。右上の T5 / S3 はつないでいる側。'),
                             (3, 'AC / DC をここから直接切り替えられます。')])])

    h('8. 新しい版に更新する', 150 * mm)
    p('更新は次の3通りです。ふつうは ① の Wi-Fi 更新がいちばん簡単です（SD カードが必要）。')
    p('① Wi-Fi で更新する（FIRMWARE UPDATE）')
    raw(lambda: [pic(firmware()),
                 marks_list([(1, 'CHECK：新しい版があるか確かめます（Wi-Fi 接続が必要）。新しい版があるとサイドバーの SETUP に印が付きます。'),
                             (2, 'UPDATE NOW：新しい版をダウンロードして SD カードに保存し、自動で再起動して「アップデーター」画面に移り、そこで書き込んで新しい版が起動します。登録した号機と設定はそのまま（SD カードが必要）。'),
                             (3, 'C6 RADIO：Tab5 の無線チップを 8台用に書き換える画面（9章）。'),
                             (4, '今の版と、新しい版があるかどうか。')])])
    h('② アップデーター画面（SD 更新・カードリーダー・通常起動）', 150 * mm)
    raw(lambda: [pic(bootselect(), '電源を入れた直後や、Wi-Fi 更新の途中などに出ます。'),
                 marks_list([(1, 'NORMAL BOOT：ふつうに起動します。'),
                             (2, 'UPDATE FROM SD：SD カードの DP フォルダに BODY.BIN（新しいファーム）を置いておくと、ここから書き込めます（PC も Wi-Fi も不要）。'),
                             (3, 'USB CARD READER：Tab5 を PC の USB-C につなぐと、SD カードが PC のドライブとして見えます。ファームの入れ替えやログの取り出しに使えます。'),
                             (4, '何も押さずに 15 秒たつと、自動的に NORMAL BOOT します。')])])
    p('③ PC から USB で書き込む：3章と同じ書き込みページから、いつでも入れ直せます。')

    h('9. 台数を増やす', 150 * mm)
    p('① Tab5 だけで8台にする（C6 RADIO）')
    raw(lambda: [pic(c6radio()),
                 marks_list([(1, 'CHECK：書き込める版を GitHub に確かめます（Wi-Fi 接続が必要）。'),
                             (2, '「8台版 (8)」を押し、確認画面で YES, WRITE を押すと書き込みます。元に戻すときは「標準版 (3)」。終わると Tab5 が自動で再起動します（数分）。途中で電源を切らないでください。'),
                             (3, '書き込み後はステータスバーの「B ○/3」が「B ○/8」に変わります。'),
                             (4, '今の無線チップの版と、つなげる台数（標準版は 3、8台版は 8）。')])])
    p('② CoreS3 子機でさらに5台（最大13台）')
    raw(lambda: [cores3(), Spacer(0, 4)])
    b(['M5Stack CoreS3 を、Tab5 の USB-A 端子にデータ通信対応の USB A-C ケーブルでつなぎます。',
       'Tab5 を Wi-Fi につなぎ、DEVICE 画面下の CORES3 の欄 →「v3 を書く」→「書き込む」。「Done. The sub unit is running.」で完了（PC 不要）。',
       '以後、号機は自動で Tab5 と CoreS3 に振り分けられます。決めたいときは 5章の ADD か 6章のつなぐ側で選びます。'])

    # sections carried over from the text guide (make_guides.EASY), renumbered
    def old(title):
        i = next(k for k, x in enumerate(G.EASY) if x[0] == 'h' and x[1].endswith(title))
        out = []
        for x in G.EASY[i + 1:]:
            if x[0] == 'h':
                break
            out.append(x)
        return out
    def fix(bl):
        rep = [('（12章）', '（12章）'), ('11章', '10章'), ('1号機〜3号機 / 次の号機', '「1号機」など番号 / 次の号機')]
        def f(t):
            for a, b in rep:
                t = t.replace(a, b)
            return t
        if bl[0] in ('p',):
            return (bl[0], f(bl[1]))
        if bl[0] == 'b':
            return ('b', [f(x) for x in bl[1]])
        if bl[0] == 'c':
            return ('c', f(bl[1]), f(bl[2]))
        if bl[0] == 't':
            return ('t', bl[1], [[f(c) for c in r] for r in bl[2]], bl[3])
        return bl
    h('10. 声・Wi-Fi・Siri で操作する', 150 * mm)
    p('Wi-Fi（iPhone のテザリングなど）につなぐと、声・ブラウザ・Siri から操作できます（初期状態はオフ）。SETUP または DEVICE → WIFI で SSID とパスワードを入れて接続すると、ステータスバーに IP アドレス（例 172.20.10.3）が出ます。切れても戻れば自動で再接続します。')
    p('① 声で操作する（本体のマイク）')
    b(['Tab5 本体のマイクに話しかけて操作できます。使うには音声認識サービスのキーが必要です（Groq は無料・カード不要。OpenAI も使えます）。',
       'SETUP の「VOICE COMMAND（マイク）」画面に出る QR か、同じ Wi-Fi のスマホで http://（Tab5 の IP アドレス）/mic を開いてキーを入れます（最大3枚まで登録でき、無料枠の上限になると自動で次のキーに切り替わります）。',
       '話し方は2通りです。画面左下の SPEAK を押して話す／「CALL BY NAME」をオンにして、ウェイクワード（初期は「アイリス」）を呼んでから話す（ボタンを押さずに使えます）。',
       '例：「1号機のACを切って」「2号機のDCをオン」「全部のACをオフ」「残量は」「明るさ5」「照明を消して」「気温」「今何時」「テザリングをオン」「iPhoneはどこ」。'])
    c('しゃべった声はどこへ行く？', 'ウェイクワード（名前）の聞き取りは Tab5 の中だけで行い、外には出ません。SPEAK や名前のあとに話した「指示の文」だけが音声認識サービスに送られ、保存もされません。')
    p('② 音声案内（読み上げ）')
    b(['操作の結果を日本語の声（VOICEVOX：ずんだもん）で読み上げます。VOICE COMMAND 画面の「音声案内」でオン／オフできます。',
       '音量は SETUP の「音声案内の音量」で、操作音（ビープ）とは別に調整できます。',
       'Bluetooth スピーカーから流すこともできます（下の ⑥）。'])
    p('③ ブラウザ（bluetti.local）。同じ Wi-Fi のスマホ・PC で http://bluetti.local/ を開くと、操作ページと設定（/settings）・統計（/stats、12章）・SD（/sd）・Siri 追加（/shortcuts）のリンクがあります。')
    p('④ Siri（「電源」ショートカット）。Safari で http://bluetti.local/shortcuts を開き「電源 を追加」を押すか、本体 SETUP 画面の QR を iPhone のカメラで読みます。追加後は Siri に次のように話します。')
    B.append(('t', ['話す言葉', '動作'], [
        ['「1号機」など番号 / 次の号機', '表示する号機を切り替え。'],
        ['残量は', '表示中の号機の残量・残り Wh・AC/DC の状態を読み上げ。'],
        ['AC オン／AC オフ、DC オン／DC オフ', '表示中の号機の AC / DC を切り替え。'],
        ['明るさ0〜明るさ10', '外部照明の明るさ（0 で消灯）。Grove - MOSFET 接続時のみ。'],
    ], [46, 128]))
    p('⑤ iPhone のインターネット共有を、触らずにオンにする（サイレントSiri）。USB の Bluetooth ドングル（エレコム LBT-UAN06C2 で確認）を Tab5 の USB-A に挿して使います。声は出ません。')
    b(['設定 → ネットワーク → Wi-Fi・テザリング →「スマホの Wi-Fi」に、iPhone の Wi-Fi とパスワードを登録します。',
       '設定 → ネットワーク → サイレントSiri で「サイレントSiriを使う」をオンにし、「iPhone とのペアリング」で iPhone を選びます（iPhone は Bluetooth の画面を開いておきます）。',
       '「共有をオン」で試します。うまくいったら「自動で Siri を呼ぶ」をオンにします。iPhone はロックしたままで使えます（iPhone の設定で、ロック中の Siri を許可しておいてください）。'])
    h('⑥ CarPlay 中も使う（BTスピーカーとボイスSiri）', 165 * mm)
    p('CarPlay 中はサイレントSiri で頼めません。代わりに、Bluetooth スピーカーから「ヘイSiri」を流して iPhone に聞かせます。設定 → ネットワーク → BTスピーカーとボイスSiri を開きます。')
    raw(lambda: [pic(voicesiri(), '図はイメージです。'),
                 marks_list([(1, 'スピーカー：ペアリング待ちにしたスピーカーを探して登録します（最初の1回）。'),
                             (2, '「ヘイSiri」の録音：iPhone に声を登録した本人が「ヘイSiri」とだけ録音します。録音は SD カードにだけ残ります。'),
                             (3, 'サイレントSiri で頼めなかったときだけ、自動で流します（続けて最大3回）。サイレントSiri のページの「サイレントSiriを使う」「自動で Siri を呼ぶ」もオンにしておきます。'),
                             (4, '押すとすぐ流します。スピーカーの電源を入れ、iPhone の近くに置いて試してください。音は約3秒後に出ます。'),
                             (5, '音声案内を、このスピーカーから流します。'),
                             (6, '節電で電源が切れるのを防ぎます。機種によっては、それでも切れることがあります。車では給電したまま使うのが確実です。')])])
    h('11. 音・明るさ')
    B.extend(old('音と音量'))
    p('明るさは、ステータスバーを左右にスライドして変えられます（指を離すと保存）。SETUP でも設定できます。')
    h('12. SD カード（自動バックアップと記録）')
    B.extend(old('SD カード（自動バックアップと記録）'))
    B.append(('t', ['スクリーンショット', '使い方'], [
        ['撮る', 'ステータスバー（最上段）に指を置き、動かさずに押し続けます。タップ音のあとにもう一度音が鳴れば保存完了（SD カードが必要）。'],
        ['保存先', 'SD カードの SCR001.BMP、SCR002.BMP …（1枚 約1.8MB）。'],
        ['見る', '同じ Wi-Fi のスマホで http://bluetti.local/sd を開き、「スクリーンショット」の下の名前を押すと画像が出ます（長押しで写真に保存）。'],
    ], [40, 134]))
    h('13. CELL 画面（セル電圧）')
    B.extend(old('CELL 画面（セル電圧）'))
    h('14. 充電・放電などの詳細設定（AORA 機種）')
    B.extend(old('充電・放電などの詳細設定（AORA 機種）'))
    p('号機の設定（6章）の CHARGE SETTINGS から開きます。')
    h('15. Display Plus Home（大画面で見る）', 150 * mm)
    p('iPad・タブレット・スマホのブラウザで見る大画面です。寄付の合計が3,000円以上の方への、お礼の機能です（Homeコードが必要）。')
    raw(lambda: [photo('home-main.jpg', 118, '画面の数値は見本です。')])
    b(['はじめに：Tab5 の 設定 → ネットワーク → Display Plus Home で「コードを入力する」を押し、Homeコードを入れます（1回だけ）。',
       '開き方：Tab5 と同じ Wi-Fi につなぎ、Tab5 に出る QR を読むか http://bluetti.local/home を開いて「ホーム画面に追加」します。',
       '「今日の残量」を押すと、日・月・年のグラフと一覧表を見られます。号機の枠を押すと、その号機だけのグラフになります。',
       '右上の「セル」で、号機と拡張パックのセル電圧と、最高・最低の差を見られます（出る内容は機種で変わります）。',
       'AC / DC は、オンは押すだけ、オフは長押しです。LED（ライトのある機種だけ）、照明、Tapo もここから操作できます。',
       '「ルール」で自動ルールを、右上の歯車で Tab5 の明るさ・音量・タッチ・号機の名前を変えられます（自宅の Wi-Fi だけ）。'])
    raw(lambda: [photo2('home-month.jpg', 'home-cell.jpg', '左：月のグラフ　右：セルの電圧')])
    h('外出先からも見る（Display Plus Gate・試作）', 110 * mm)
    p('自宅に M5Stack CoreS3 を1台置くと、外出先からも同じアイコンで見られます。ルーターの設定はいりません。外からは見るだけで、操作はできません。')
    b(['① CoreS3 を Tab5 の USB-A にデータ通信対応のケーブルでつなぎます（USB ドングルは外します）。',
       '② Display Plus Home の画面の「外からも見る」→「書き込む」を押します。CoreS3 の今のプログラムは消えます。',
       '③ CoreS3 の画面の QR をスマホで読み、Tailscale（無料の VPN）にログインします。Wi-Fi は Tab5 から自動で届きます。この QR は人に見せないでください。',
       '④ 見る側の iPad やスマホに Tailscale アプリを入れ、同じアカウントでオンにします。',
       '⑤ 自宅で一度 Home のアイコンを開きます。次からは、自宅でも外でも同じアイコンで開けます。'])
    b(['CoreS3 は電源につないだまま、Tab5 の Bluetooth が届く場所に置きます。',
       'Tailscale の管理画面で display-plus の「Disable key expiry」を選ぶと、ログインが切れません。',
       '外で白い画面になるときは、自宅で一度アイコンを開き直すか、http://display-plus/ を開いてください。'])
    h('16. 困ったとき')
    B.append(('t', ['こんなとき', 'やること'], [
        ['号機が NEARBY に出ない', '公式アプリの接続を解除する。号機を Tab5 に近づけて RESCAN。'],
        ['CONNECTING のまま', '数十秒待つ（自動でやり直します）。直らなければ号機の電源を入れ直す。'],
        ['4台目からつながらない', 'C6 RADIO で無線チップを8台版にしたか、ステータスバーの「B ○/8」で確認。'],
        ['子機が見つからない', 'CoreS3 のリセットボタンを緑のランプが付くまで約3秒長押しして、もう一度「v3 を書く」。'],
        ['更新に失敗した', 'もう一度 UPDATE NOW。だめなら PC から書き込みページ（flash-tool.html）で書き直す（設定は残ります）。'],
        ['アイリスが反応しない', '大きな更新のあとは、ウェイクワード（アイリス）をもう一度登録してください（最初に設定したときと同じ手順です）。'],
        ['登録した号機を消したい', '号機の設定（6章）で FORGET。'],
        ['ボイスSiri に Siri が反応しない', 'スピーカーを iPhone に近づける。音が割れない音量にする。静かな場所で「ヘイSiri」を録音し直す。iPhone は伏せずに置く。'],
        ['画面が固まった', '数十秒で自動的に再起動します。直らなければ電源を入れ直してください。'],
        ['Siri が「接続できません」', 'ステータスバーに IP が出ているか確認し、URL の bluetti.local をその IP に変えて試します。'],
    ], [52, 122]))
    h('17. 注意事項とクレジット', 40 * mm)
    B.extend(old('注意事項とクレジット'))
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
                      '画面の図を見ながら、書き込みから号機の登録・操作・台数の増やし方まで順に説明します。',
                      [('p', 'プログラムの知識はいりません。最初の書き込みだけ PC（Chrome / Edge）を使います。')],
                      FW_VER + ' ／ 非公式ツールです。BLUETTI 社・M5Stack 社とは関係ありません。',
                      blocks)
    finally:
        G.render_blocks = orig


if __name__ == '__main__':
    main()
