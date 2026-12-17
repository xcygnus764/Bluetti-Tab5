#!/usr/bin/env python3
"""Draw main/donate.bin, the Japanese part of the Tab5 opening screen.

800x384 RGB565 (little endian). The name above it is LVGL text (showDonate()).
  python3 scripts/make_opening.py [preview.png]
"""
import os, sys
from PIL import Image, ImageDraw, ImageFont

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
W, H = 800, 384
BG, CYAN, AMBER, LIGHT, GRAY = (10, 15, 22), (45, 240, 223), (245, 181, 58), (222, 236, 240), (127, 166, 186)
FONT = "/usr/share/fonts/opentype/noto/NotoSansCJK-%s.ttc"


def font(size, bold=False):
    return ImageFont.truetype(FONT % ("Bold" if bold else "Regular"), size, index=0)


im = Image.new("RGB", (W, H), BG)
d = ImageDraw.Draw(im)
d.text((W // 2, 30), "寄付・サポートのお願い", font=font(40, True), fill=CYAN, anchor="mm")
d.text((W // 2, 78), "開発は皆さまの寄付で成り立っています", font=font(24), fill=LIGHT, anchor="mm")

d.rounded_rectangle((20, 116, 490, 246), 14, fill=(16, 25, 33), outline=CYAN, width=2)
d.text((255, 148), "PayPay で送れます", font=font(25), fill=GRAY, anchor="mm")
d.text((255, 202), "ID : xcygnus7641", font=font(46, True), fill=AMBER, anchor="mm")
d.text((255, 278), "任意の寄付で、開発の継続を", font=font(23), fill=GRAY, anchor="mm")
d.text((255, 308), "応援いただけると嬉しいです。", font=font(23), fill=GRAY, anchor="mm")
d.text((255, 354), "使っていただくだけでも大歓迎です！", font=font(25), fill=LIGHT, anchor="mm")

qr = Image.open(os.path.join(ROOT, "docs", "line_openchat_qr.png")).convert("RGB").resize((232, 232), Image.LANCZOS)
im.paste(qr, (538, 112))
d.text((654, 364), "サポートチャット（LINE）", font=font(22, True), fill=CYAN, anchor="mm")

out = bytearray()
px = im.load()
for r, g, b in (px[x, y] for y in range(H) for x in range(W)):
    v = (r >> 3) << 11 | (g >> 2) << 5 | b >> 3
    out += bytes((v & 255, v >> 8))
open(os.path.join(ROOT, "main", "donate.bin"), "wb").write(out)
print("main/donate.bin", len(out))
if len(sys.argv) > 1:
    im.save(sys.argv[1])
