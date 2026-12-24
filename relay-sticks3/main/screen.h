// The screen, 240 x 135. Apart from the rest so that it can be drawn on a computer too.
struct View {
  int page, clients, ch, rssi, bat;
  bool set, joined, net, badPass;
  float d, u, max;
  const char *ap, *pass, *host;
};
template <class C> static void paint(C &c, const View &v) {
  const uint32_t BG = 0x0B0F17u, W = 0xE6F2F0u, G = 0x5FD38Au, Y = 0xF5B53Au, D = 0x8AA0A8u, B = 0x9FD4DFu;
  c.fillScreen(c.color888(BG >> 16, BG >> 8 & 255, BG & 255));
  auto col = [&](uint32_t x) { c.setTextColor(c.color888(x >> 16, x >> 8 & 255, x & 255)); };
  auto txt = [&](const char *s, int x, int y, uint32_t k) { col(k); c.drawString(s, x, y); };
  c.setTextDatum(lgfx::top_left);
  c.setFont(&fonts::efontJA_16);
  c.setTextSize(1);
  char b[64];
  if (v.page) {  // a QR code on the left, words on the right
    char q[120];
    if (v.page == 1) snprintf(q, sizeof(q), "WIFI:T:WPA;S:%s;P:%s;;", v.ap, v.pass);
    else snprintf(q, sizeof(q), "http://%s/", v.host);
    c.fillRect(0, 0, 135, 135, c.color888(255, 255, 255));
    c.qrcode(q, 9, 9, 117, v.page == 1 ? 3 : 2);
    if (v.page == 1) {
      txt("1. Wi-Fi に", 143, 4, Y);
      txt("つなぐ", 143, 22, Y);
      txt("カメラで読む", 143, 44, W);
      c.setFont(&fonts::Font0);
      txt(v.ap, 143, 70, B);
      txt(v.pass, 143, 84, B);
    } else {
      txt("2. ページを", 143, 4, Y);
      txt("ひらく", 143, 22, Y);
      txt("カメラで読む", 143, 44, W);
      c.setFont(&fonts::Font0);
      txt(v.host, 143, 70, B);
    }
    c.setFont(&fonts::efontJA_16);
    txt("A：次へ", 143, 114, D);
    return;
  }
  const char *s = !v.set ? "iPhone が未設定" : v.net ? "中継しています" : v.joined ? "確認しています" : v.badPass ? "パスワード違い？" : "iPhone をさがす";
  txt(s, 6, 4, v.net ? G : Y);
  if (v.bat >= 0) {
    snprintf(b, sizeof(b), "電池%d%%", v.bat);
    c.setTextDatum(lgfx::top_right);
    txt(b, 234, 4, D);
    c.setTextDatum(lgfx::top_left);
  }
  c.setFont(&fonts::FreeSansBold24pt7b);
  snprintf(b, sizeof(b), "%.1f", v.d);
  txt(b, 6, 28, W);
  const int w = c.textWidth(b);
  c.setFont(&fonts::efontJA_16);
  txt("Mbps", 14 + w, 50, D);
  snprintf(b, sizeof(b), "最高 %.1f   送り %.1f", v.max, v.u);
  txt(b, 6, 74, B);
  if (v.joined) snprintf(b, sizeof(b), "iPhone %ddBm  ch%d  機器%d台", v.rssi, v.ch, v.clients);
  else snprintf(b, sizeof(b), "機器%d台", v.clients);
  txt(b, 6, 94, W);
  txt("A：つなぎ方  B：画面を消す", 6, 115, D);
}
