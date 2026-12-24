// The screen, 240 x 135. Apart from the rest so that it can be drawn on a computer too.
struct View {
  int page, clients, ch, rssi, bat, cur;
  bool set, joined, net, badPass;
  float d, u, max;
  const char *ap, *pass, *host;
  const char *dongle;  // CoreS3 only
  bool dongleOk;
  bool usb;            // CoreS3: over the cable, not over Bluetooth
  int bt;              // 0 Wi-Fi, 1 over Bluetooth, 2 and it answers
  bool charging;
};
template <class C> static void paint(C &c, const View &v) {
  const uint32_t BG = 0x0B0F17u, W = 0xE6F2F0u, G = 0x5FD38Au, Y = 0xF5B53Au, D = 0x8AA0A8u, B = 0x9FD4DFu;
  c.fillScreen(c.color888(BG >> 16, BG >> 8 & 255, BG & 255));
  auto col = [&](uint32_t x) { c.setTextColor(c.color888(x >> 16, x >> 8 & 255, x & 255)); };
  auto txt = [&](const char *s, int x, int y, uint32_t k) { col(k); c.drawString(s, x, y); };
  c.setTextDatum(lgfx::top_left);
  c.setFont(&fonts::efontJA_16);
  c.setTextSize(1);
  char b[100];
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
  const char *s = v.bt ? v.bt == 2 ? "USB で中継中" : "USB を確認中" : !v.set ? "元が未設定" : v.net ? "中継しています" : v.joined ? "確認しています" : v.badPass ? "パスワード違い？" : "さがしています";
  txt(s, 6, 4, (v.bt ? v.bt == 2 : v.net) ? G : Y);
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
  if (v.joined) snprintf(b, sizeof(b), "回線%d %ddBm  ch%d  機器%d台", v.cur, v.rssi, v.ch, v.clients);
  else snprintf(b, sizeof(b), "機器%d台", v.clients);
  txt(b, 6, 94, W);
  snprintf(b, sizeof(b), "USB：%s", v.dongle ? v.dongle : "");
  txt(b, 6, 115, v.dongleOk ? G : D);
}

// The CoreS3's, 320 x 240.
template <class C> static void paint_big(C &c, const View &v) {
  const uint32_t BG = 0x0B0F17u, W = 0xE6F2F0u, G = 0x5FD38Au, Y = 0xF5B53Au, D = 0x8AA0A8u, B = 0x9FD4DFu;
  c.fillScreen(c.color888(BG >> 16, BG >> 8 & 255, BG & 255));
  auto txt = [&](const char *s, int x, int y, uint32_t k) { c.setTextColor(c.color888(k >> 16, k >> 8 & 255, k & 255)); c.drawString(s, x, y); };
  c.setTextDatum(lgfx::top_left);
  c.setTextSize(1);
  c.setFont(&fonts::efontJA_24);
  char b[120];
  if (v.page) {
    char q[120];
    if (v.page == 1) snprintf(q, sizeof(q), "WIFI:T:WPA;S:%s;P:%s;;", v.ap, v.pass);
    else snprintf(q, sizeof(q), "http://%s/", v.host);
    txt(v.page == 1 ? "1. Wi-Fi につなぐ" : "2. ページをひらく", 8, 6, Y);
    c.fillRect(8, 40, 164, 164, c.color888(255, 255, 255));
    c.qrcode(q, 17, 49, 146, v.page == 1 ? 3 : 2);
    c.setFont(&fonts::efontJA_16);
    txt("カメラで読む", 184, 44, W);
    txt(v.page == 1 ? v.ap : v.host, 184, 84, B);
    if (v.page == 1) txt(v.pass, 184, 108, B);
    txt("画面をタッチ：次へ", 8, 216, D);
    return;
  }
  if (v.bt) txt(v.bt == 2 ? (v.usb ? "USB で中継中" : "BT で中継中") : v.usb ? "USB を確認中" : "BT を確認中", 8, 6, v.bt == 2 ? G : Y);
  else txt(!v.set ? "ネットの元が未設定" : v.net ? "中継しています" : v.joined ? "確認しています" : v.badPass ? "パスワード違い？" : "さがしています", 8, 6, v.net ? G : Y);
  if (v.bat >= 0) {
    snprintf(b, sizeof(b), "%s%d%%", v.charging ? "充電" : "", v.bat);
    c.setTextDatum(lgfx::top_right);
    txt(b, 312, 6, D);
    c.setTextDatum(lgfx::top_left);
  }
  c.setFont(&fonts::FreeSansBold24pt7b);
  snprintf(b, sizeof(b), "%.1f", v.d);
  txt(b, 8, 44, W);
  const int w = c.textWidth(b);
  c.setFont(&fonts::efontJA_24);
  txt("Mbps", 18 + w, 58, D);
  snprintf(b, sizeof(b), "最高 %.1f  送り %.1f", v.max, v.u);
  txt(b, 8, 100, B);
  if (v.bt) snprintf(b, sizeof(b), "%s テザリング 機器%d台", v.usb ? "USB" : "BT", v.clients);
  else if (v.joined) snprintf(b, sizeof(b), "回線%d %ddBm 機器%d台", v.cur, v.rssi, v.clients);
  else snprintf(b, sizeof(b), "機器%d台", v.clients);
  txt(b, 8, 132, W);
  c.setFont(&fonts::efontJA_16);
  txt("タッチ：つなぎ方   長押し：画面を消す", 8, 168, D);
  c.fillRect(0, 196, 320, 44, c.color888(0x16, 0x1E, 0x2A));
  snprintf(b, sizeof(b), "%s：%s", v.usb ? "iPhone" : "ドングル", v.dongle ? v.dongle : "");
  txt(b, 8, 202, v.dongleOk ? G : Y);
  txt("ここをタッチ：iPhone の登録", 8, 221, D);
}

// The CoreS3's Bluetooth page, with buttons.
#ifdef CONFIG_RELAY_CORES3
enum { BT_NEXT, BT_LOOK, BT_PAIR, BT_STOP, BT_YES, BT_NO, BT_PHONE };
static int bt_hit(const dongle_info_t &d, int x, int y) {
  if (d.state != DG_READY) return y >= 130 && y < 190 ? BT_LOOK : BT_NEXT;
  if (d.ask) return y < 150 ? -1 : x < 160 ? BT_YES : BT_NO;
  if (d.pairing) return y >= 206 ? BT_STOP : y >= 62 && (y - 62) / 36 < d.nph ? BT_PHONE + (y - 62) / 36 : -1;
  return y >= 130 && y < 190 ? BT_PAIR : BT_NEXT;
}
template <class C> static void paint_bt(C &c, const dongle_info_t &d, const char *words) {
  const uint32_t BG = 0x0B0F17u, W = 0xE6F2F0u, G = 0x5FD38Au, Y = 0xF5B53Au, D = 0x8AA0A8u, K = 0x1B2A38u;
  auto rgb = [&](uint32_t k) { return c.color888(k >> 16, k >> 8 & 255, k & 255); };
  c.fillScreen(rgb(BG));
  c.setTextSize(1);
  auto txt = [&](const char *s, int x, int y, uint32_t k) { c.setTextColor(rgb(k)); c.drawString(s, x, y); };
  auto btn = [&](const char *s, int x, int y, int w, int h, uint32_t k) {
    c.fillRoundRect(x, y, w, h, 8, rgb(K));
    c.drawRoundRect(x, y, w, h, 8, rgb(k));
    c.setTextDatum(lgfx::middle_center);
    txt(s, x + w / 2, y + h / 2, k);
    c.setTextDatum(lgfx::top_left);
  };
  c.setTextDatum(lgfx::top_left);
  c.setFont(&fonts::efontJA_24);
  char b[96];
  if (d.state == DG_READY && d.ask) {
    txt("iPhone と同じ数字？", 8, 8, Y);
    snprintf(b, sizeof(b), "%03u %03u", (unsigned)(d.number / 1000 % 1000), (unsigned)(d.number % 1000));
    c.setFont(&fonts::FreeSansBold24pt7b);
    c.setTextDatum(lgfx::middle_center);
    txt(b, 160, 88, W);
    c.setTextDatum(lgfx::top_left);
    c.setFont(&fonts::efontJA_24);
    btn("はい", 8, 160, 148, 64, G);
    btn("いいえ", 164, 160, 148, 64, Y);
    return;
  }
  txt("BT テザリング", 8, 6, Y);
  if (d.state == DG_READY && d.pairing) {
    c.setFont(&fonts::efontJA_16);
    txt(d.nph ? "自分の iPhone をタッチ" : "iPhone で 設定＞Bluetooth を開く", 8, 38, W);
    if (!d.nph) txt("名前が出るまでお待ちください", 8, 62, D);
    for (int k = 0; k < d.nph; k++) btn(d.ph[k][0] ? d.ph[k] : "（名前を聞いています）", 8, 62 + 36 * k, 304, 32, G);
    btn("やめる", 8, 208, 304, 30, D);
    return;
  }
  c.setFont(&fonts::efontJA_16);
  const bool ready = d.state == DG_READY;
  snprintf(b, sizeof(b), "%s：%.60s", d.state == DG_PHONE ? "iPhone" : "ドングル", ready ? "OK" : words);
  txt(b, 8, 44, ready ? G : Y);
  if (ready) txt(words, 8, 68, d.net ? G : W);
  if (ready) txt(d.paired ? "Wi-Fi が使えない間、自動で使います" : "iPhone のインターネット共有をオンに", 8, 96, D);
  c.setFont(&fonts::efontJA_24);
  btn(d.state == DG_PHONE ? "もう一度" : !ready ? "ドングルをさがす" : d.paired ? "登録をやり直す" : "iPhone を登録する", 8, 130, 304, 60, ready && d.paired ? D : G);
  c.setFont(&fonts::efontJA_16);
  txt("ほかの所をタッチ：次へ", 8, 216, D);
}
#endif
