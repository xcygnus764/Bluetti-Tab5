#include "bluetti_speed.h"
#include "bluetti_power.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "bluetti_power.h"
#include "esp_attr.h"
#include "bluetti_web.h"
#include "bluetti_sdpath.h"
#include "bluetti_voice.h"

#include <dirent.h>
#include <strings.h>
#include <sys/stat.h>

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <string>
#include <algorithm>
#include <vector>

#include "esp_http_server.h"
#include "lwip/sockets.h"
#include "bluetti_zip.h"
#include <time.h>
#include "esp_log.h"
#include "mdns.h"
#include "bluetti_dpc.h"
#include "bluetti_mic.h"
#include "bluetti_logsend.h"
#include "qrcode.h"

#include "bluetti_ble.h"
#include "bluetti_c6.h"
#include "bluetti_dongle.h"
#include "bluetti_obd.h"
#include "bluetti_weather.h"
#include "bluetti_light.h"
#include "bluetti_wifi.h"
#include "bluetti_ota.h"

static const char *TAG = "bluetti_web";
static httpd_handle_t s_httpd = nullptr;
static bool s_mdns = false;
static char s_host[24] = "";
const char *bluetti_web_host(void) { return s_host; }
static int s_extLast = 10;  // level restored by "点灯" / on

static const char *SC_DEFAULT_NAME = "電源（音声操作）";
static const char *SC_DEFAULT_URL = "https://www.icloud.com/shortcuts/8c1cdf497e0949328f3370f88861e1ef";

// ---------- small helpers ----------
static bool qarg(httpd_req_t *req, const char *key, char *out, size_t n) {
  size_t qlen = httpd_req_get_url_query_len(req) + 1;
  if (qlen <= 1) return false;
  char *q = (char *)malloc(qlen);
  if (!q) return false;
  bool ok = false;
  if (httpd_req_get_url_query_str(req, q, qlen) == ESP_OK)
    ok = httpd_query_key_value(q, key, out, n) == ESP_OK;
  free(q);
  return ok;
}
static bool hasArg(httpd_req_t *req, const char *key) {
  char v[8];
  return qarg(req, key, v, sizeof v);
}
static int argInt(httpd_req_t *req, const char *key, int def) {
  char v[16];
  return qarg(req, key, v, sizeof v) ? atoi(v) : def;
}
static esp_err_t sendText(httpd_req_t *req, const std::string &t) {
  httpd_resp_set_type(req, "text/plain; charset=utf-8");
  return httpd_resp_send(req, t.c_str(), t.size());
}
static esp_err_t sendHtml(httpd_req_t *req, const std::string &t) {
  httpd_resp_set_type(req, "text/html; charset=utf-8");
  return httpd_resp_send(req, t.c_str(), t.size());
}
static void replaceAll(std::string &s, const char *from, const char *to) {
  size_t p = 0, fl = strlen(from);
  if (!fl) return;
  while ((p = s.find(from, p)) != std::string::npos) {
    s.replace(p, fl, to);
    p += strlen(to);
  }
}
static std::string urlDecode(const std::string &in) {
  std::string out;
  for (size_t i = 0; i < in.size(); i++) {
    char c = in[i];
    if (c == '+') {
      out += ' ';
    } else if (c == '%' && i + 2 < in.size() && isxdigit((unsigned char)in[i + 1]) && isxdigit((unsigned char)in[i + 2])) {
      char h[3] = {in[i + 1], in[i + 2], 0};
      out += (char)strtol(h, nullptr, 16);
      i += 2;
    } else {
      out += c;
    }
  }
  return out;
}

// ---------- station info / actions ----------
static std::string modelOf(int i) {
  bluetti_live_t L;
  bluetti_ble_get_live(i, &L);
  if (L.model[0]) return std::string(L.model);
  char nm[24];
  if (bluetti_ble_slot_name(i, nm, sizeof(nm)) && nm[0]) return std::string(nm);
  return std::string("BLUETTI");
}
static std::string stationName(int i) { return std::to_string(i + 1) + "号機 " + modelOf(i); }

static std::string hm(int minutes) {
  if (minutes <= 0) return "0分";
  int h = minutes / 60, m = minutes % 60;
  std::string s;
  if (h > 0) s += std::to_string(h) + "時間";
  s += std::to_string(m) + "分";
  return s;
}

static const char *s_src = "web";  // who is asking (httpd handles one request at a time)
static std::string setOutput(int i, bool ac, int target, bool confirmed) {
  if (i == -2) return "その号機は登録されていません";
  if (i < 0 || !bluetti_ble_slot_valid(i)) return "機器が登録されていません";
  bluetti_live_t L;
  bluetti_ble_get_live(i, &L);
  const char *what = ac ? "AC" : "DC";
  if (!L.connected) return stationName(i) + " に接続していません";
  int on = ac ? (L.acOn ? 1 : 0) : (L.dcOn ? 1 : 0);
  if (on == target) return std::string(what) + " はすでに" + (target ? "オン" : "オフ") + "です";
  if (!ac && !target && !confirmed) return "DC をオフにするには確認が必要です";
  bluetti_ble_set_output(i, ac ? 0 : 1, target != 0);
  ui_event_output(i, ac ? 0 : 1, target != 0, s_src);
  ESP_LOGI(TAG, "No.%d %s -> %s", i + 1, what, target ? "ON" : "OFF");
  return stationName(i) + " の " + what + " を" + (target ? "オン" : "オフ") + "にしました";
}

static std::string setLedMode(int i, int mode) {
  if (i == -2) return "その号機は登録されていません";
  if (i < 0 || !bluetti_ble_slot_valid(i)) return "機器が登録されていません";
  if (mode < 0) mode = 0;
  if (mode > 3) mode = 3;
  bluetti_ble_set_led_mode(i, mode);
  ui_event_output(i, 2, mode, s_src);
  const char *nm[4] = {"消灯", "クール", "暖色", "SOS"};
  return stationName(i) + " の内蔵ライトを" + nm[mode] + "にしました";
}

static std::string extLightMsg(int level) {
  if (level < 0) level = 0;
  if (level > 10) level = 10;
  bluetti_light_set(level);
  {
    char ev[24];
    snprintf(ev, sizeof(ev), "EXT LIGHT %d", level);
    ui_event(-1, ev, s_src);
  }
  if (level > 0) s_extLast = level;
  if (level == 0) return "照明を消しました";
  return "照明を明るさ" + std::to_string(level) + "にしました";
}

static std::string sayStatus(int i) {
  if (i == -2) return "その号機は登録されていません";
  if (i < 0 || !bluetti_ble_slot_valid(i)) return "機器が登録されていません";
  bluetti_live_t L;
  bluetti_ble_get_live(i, &L);
  if (!L.connected) return stationName(i) + " に接続していません";
  std::string t = stationName(i) + "、" + (L.soc >= 0 ? "残量 " + std::to_string(L.soc) + " パーセント。" : std::string("電池なし。"));
  float rem = ui_remwh(i);
  if (rem >= 0) t += "残り約 " + std::to_string((int)(rem + 0.5f)) + " ワットアワー。";
  t += std::string("AC は") + (L.acOn ? "オン" : "オフ");
  if (L.acOn) t += "、出力 " + std::to_string(L.acOut) + " ワット";
  t += std::string("。DC は") + (L.dcOn ? "オン" : "オフ");
  if (L.dcOn) t += "、出力 " + std::to_string(L.dcOut) + " ワット";
  t += "。";
  int in = (L.acIn > 0 ? L.acIn : 0) + (L.dcIn > 0 ? L.dcIn : 0);
  if (in > 0) t += "入力 " + std::to_string(in) + " ワットで充電中です。";
  if (L.chgState == 1 && L.minFull > 0)
    t += "このペースで満充電まで約 " + hm(L.minFull) + "です。";
  else if (L.minEmpty > 0 && (L.acOut > 0 || L.dcOut > 0))
    t += "このペースであと約 " + hm(L.minEmpty) + "使えます。";
  return t;
}

static std::string statusJson(int i) {
  if (i < 0 || !bluetti_ble_slot_valid(i)) return "{\"ok\":false}";
  bluetti_live_t L;
  bluetti_ble_get_live(i, &L);
  int cap = bluetti_ble_slot_cap_wh(i);
  float rem = ui_remwh(i);
  char b[400];
  snprintf(b, sizeof b,
           "{\"ok\":true,\"st\":%d,\"model\":\"%s\",\"connected\":%s,\"soc\":%d,\"ac\":%d,\"dc\":%d,"
           "\"acIn\":%d,\"acOut\":%d,\"dcIn\":%d,\"dcOut\":%d,\"capWh\":%d,\"remainWh\":%.0f,\"calcPct\":%.1f}",
           i + 1, modelOf(i).c_str(), L.connected ? "true" : "false", L.soc, L.acOn ? 1 : 0, L.dcOn ? 1 : 0,
           L.acIn, L.acOut, L.dcIn, L.dcOut, cap, rem, (rem >= 0 && cap > 0) ? rem * 100.0f / cap : -1.0f);
  return b;
}

static int webSlot(httpd_req_t *req) {
  char v[8];
  if (qarg(req, "st", v, sizeof v)) {
    int n = atoi(v);
    if (n >= 1 && n <= BLUETTI_MAX_UNITS && bluetti_ble_slot_valid(n - 1)) return n - 1;
    return -2;
  }
  return ui_active_unit();
}

// ---------- a CoreS3 child's unit (code = k * 100 + st) ----------
static bool childUnit(int code, dpc_unit_t *out) {
  dpc_unit_t u[DPC_UNITS];
  int nu = bluetti_dpc_units(code / 100, u, DPC_UNITS);
  for (int j = 0; j < nu; j++)
    if (u[j].st == code % 100) {
      *out = u[j];
      return true;
    }
  return false;
}
static std::string childName(int code) {
  dpc_unit_t u;
  std::string n = (bluetti_dpc_is_tab(code / 100) ? "タブ" + std::string(bluetti_dpc_tag(code / 100) + 1) : "サブ" + std::to_string(bluetti_dpc_num(code / 100))) + "-" + std::to_string(code % 100);
  if (childUnit(code, &u)) n += std::string(" ") + u.model;
  return n;
}
static std::string childSay(int code) {
  dpc_unit_t u;
  if (!childUnit(code, &u) || !u.connected) return childName(code) + " はつながっていません";
  std::string t = childName(code) + "、" + (u.soc >= 0 ? "残量 " + std::to_string(u.soc) + " パーセント。" : std::string("電池なし。"));
  t += std::string("AC は") + (u.ac > 0 ? "オン" : "オフ");
  if (u.ac > 0) t += "、出力 " + std::to_string(u.acOut) + " ワット";
  t += std::string("。DC は") + (u.dc > 0 ? "オン" : "オフ");
  if (u.dc > 0) t += "、出力 " + std::to_string(u.dcOut) + " ワット";
  t += "。";
  int in = u.acIn + u.dcIn;
  if (in > 0) t += "入力 " + std::to_string(in) + " ワットで充電中です。";
  return t;
}
static std::string childSwitch(int code, bool ac, bool on) {
  if (!bluetti_dpc_switch(code / 100, code % 100, ac, on))
    return childName(code) + " に送れません（つながっていないか、送信中です）";
  return childName(code) + " の " + (ac ? "AC" : "DC") + " を" + (on ? "オン" : "オフ") + "にしました";
}

// ---------- voice (Siri "電源" shortcut) ----------
static std::string voiceNormalize(std::string t) {
  static const char *rep[][2] = {
      {"０", "0"}, {"１", "1"}, {"２", "2"}, {"３", "3"}, {"４", "4"}, {"５", "5"}, {"６", "6"}, {"７", "7"},
      {"８", "8"}, {"９", "9"}, {"Ａ", "A"}, {"Ｃ", "C"}, {"Ｄ", "D"}, {"Ｏ", "O"}, {"Ｎ", "N"}, {"Ｆ", "F"},
      {"エーシー", "AC"}, {"えーしー", "AC"}, {"エイシー", "AC"}, {"ＡＣ", "AC"}, {"Ac", "AC"}, {"ac", "AC"}, {"交流", "AC"},
      {"ディーシー", "DC"}, {"でぃーしー", "DC"}, {"ディシー", "DC"}, {"デイシー", "DC"}, {"ＤＣ", "DC"}, {"Dc", "DC"}, {"dc", "DC"},
      {"デーシー", "DC"}, {"直流", "DC"}, {"一番", "1番"}, {"二番", "2番"}, {"三番", "3番"}, {"四番", "4番"},
      {"いちばん", "1番"}, {"にばん", "2番"}, {"さんばん", "3番"}, {"よんばん", "4番"}, {" ", ""}, {"　", ""},
      {"一号機", "1号機"}, {"二号機", "2号機"}, {"三号機", "3号機"}, {"四号機", "4号機"}, {"いちごうき", "1号機"},
      {"にごうき", "2号機"}, {"さんごうき", "3号機"}, {"よんごうき", "4号機"}, {"号器", "号機"},
      {"転倒", "点灯"}, {"店頭", "点灯"}, {"こき", "子機"},
      // Siri hears "サブ" far better than "子機": both name a CoreS3 child
      {"サブ", "子機"}, {"さぶ", "子機"}, {"ＳＵＢ", "子機"}, {"SUB", "子機"}, {"Sub", "子機"}, {"sub", "子機"},
      {"子機ワン", "子機1"}, {"子機ツー", "子機2"}, {"子機スリー", "子機3"}, {"子機フォー", "子機4"},
      {"子機いち", "子機1"}, {"子機に", "子機2"}, {"子機さん", "子機3"}, {"子機よん", "子機4"},
      {"子機一", "子機1"}, {"子機二", "子機2"}, {"子機三", "子機3"}, {"子機四", "子機4"},
      {"子機五", "子機5"}, {"子機六", "子機6"}, {"子機七", "子機7"}, {"子機八", "子機8"}};
  for (auto &r : rep) replaceAll(t, r[0], r[1]);
  for (size_t i = 0; i < t.size(); i++)
    if (t[i] >= 'a' && t[i] <= 'z') t[i] = t[i] - 32;
  return t;
}
static bool hasWord(const std::string &t, std::initializer_list<const char *> words) {
  for (auto w : words)
    if (t.find(w) != std::string::npos) return true;
  return false;
}
static int parseLevel(const std::string &t) {
  if (t.find("10") != std::string::npos) return 10;
  static const struct { const char *w; int n; } R[] = {
      {"じゅう", 10}, {"十", 10}, {"寿", 10}, {"きゅう", 9}, {"九", 9}, {"級", 9},
      {"はち", 8}, {"八", 8}, {"しち", 7}, {"なな", 7}, {"七", 7}, {"ろく", 6}, {"六", 6},
      {"いち", 1}, {"一", 1}, {"位置", 1}, {"さん", 3}, {"三", 3}, {"よん", 4}, {"四", 4}, {"師", 4},
      {"ご", 5}, {"五", 5}, {"後", 5}, {"語", 5}, {"御", 5}, {"に", 2}, {"二", 2},
      {"し", 4}, {"く", 9}, {"ぜろ", 0}, {"零", 0}};
  for (auto &e : R)
    if (t.find(e.w) != std::string::npos) return e.n;
  for (char c : t)
    if (c >= '0' && c <= '9') return c - '0';
  return -1;
}
static std::string voiceCommand(std::string text, bool confirmed) {
  (void)confirmed;
  for (int k = 0; k < 2 && text.find('%') != std::string::npos; k++) text = urlDecode(text);
  std::string t = voiceNormalize(text);
  ESP_LOGI(TAG, "[voice] '%s'", t.c_str());
  const char *help =
      "「1号機」から「13号機」、「サブ1」「サブ1の2号機」、「次の号機」、「残量」、「AC オン」「AC オフ」「DC オン」「DC オフ」、照明の「明るさ0〜10」のどれかを話してください";
  if (t.empty())
    return "言葉が届いていません。ショートカットの URL の最後に「音声入力されたテキスト」が付いているか確認してください";

  if (hasWord(t, {"明るさ", "あかるさ", "点灯", "消灯"})) {
    if (hasWord(t, {"消灯", "けして", "けす"})) return extLightMsg(0);
    int n = parseLevel(t);
    if (n >= 0) return extLightMsg(n);
    if (hasWord(t, {"点灯", "つけて", "つけ"})) return extLightMsg(s_extLast);
    return "照明は「明るさ0」から「明るさ10」で操作してください（0で消灯）";
  }
  bool ac = t.find("AC") != std::string::npos, dc = t.find("DC") != std::string::npos;
  bool on = hasWord(t, {"オン", "ON", "音"});
  bool off = hasWord(t, {"オフ", "OFF"});
  if (ac || dc) {
    if (ac && dc) return help;
    if (on == off) return std::string(ac ? "AC" : "DC") + " オンか " + (ac ? "AC" : "DC") + " オフで話してください";
    if (ui_active_remote() >= 0) return childSwitch(ui_active_remote(), ac, on);
    return setOutput(ui_active_unit(), ac, on ? 1 : 0, true);
  }
  if (hasWord(t, {"次", "つぎ"})) {
    int to = ui_next_unit();
    if (to < 0) return "機器が登録されていません";
    return (to >= 1000 ? childName(to - 1000) : stationName(to)) + " を表示しました";
  }
  // "子機1" / "子機1の2号機": a unit on a CoreS3 child
  if (size_t cp = t.find("子機"); cp != std::string::npos) {
    int num = atoi(t.c_str() + cp + strlen("子機"));
    int k = -1;
    for (int c = 0; c < bluetti_dpc_count(); c++)
      if (bluetti_dpc_num(c) == num) k = c;
    if (k < 0) return "サブ" + std::to_string(num > 0 ? num : 0) + "は登録されていません";
    dpc_unit_t u[DPC_UNITS];
    int nu = bluetti_dpc_units(k, u, DPC_UNITS);
    if (nu == 0) return "サブ" + std::to_string(num) + "の号機が見えません";
    int st = u[0].st;
    size_t gp = t.find("号", cp);
    if (gp != std::string::npos) {  // "...の2号機": the digits just before 号
      size_t b = gp;
      while (b > cp && t[b - 1] >= '0' && t[b - 1] <= '9') b--;
      if (b < gp) st = atoi(t.c_str() + b);
    }
    int code = k * 100 + st;
    dpc_unit_t one;
    if (!childUnit(code, &one)) return childName(code) + " は登録されていません";
    ui_set_active_remote(code);
    return childName(code) + " を表示しました";
  }
  // highest number first: "11号機" also contains "1号"
  for (int i = BLUETTI_MAX_UNITS - 1; i >= 0; i--) {
    std::string n = std::to_string(i + 1);
    if (t.find(n + "号") == std::string::npos) continue;
    if (!bluetti_ble_slot_valid(i)) return n + "号機は登録されていません";
    ui_set_active_unit(i);
    return stationName(i) + " を表示しました";
  }
  if (hasWord(t, {"残量", "残り", "ざんりょう"}))
    return ui_active_remote() >= 0 ? childSay(ui_active_remote()) : sayStatus(ui_active_unit());
  return std::string("分かりませんでした。") + help;
}

// ---------- QR code (rendered on-device as inline SVG, no external service) ----------
EXT_RAM_BSS_ATTR static uint8_t s_qr[64 * 64];
static int s_qrSize = 0;
static void qr_cb(esp_qrcode_handle_t h) {
  int n = esp_qrcode_get_size(h);
  if (n > 64) n = 64;
  s_qrSize = n;
  for (int y = 0; y < n; y++)
    for (int x = 0; x < n; x++) s_qr[y * 64 + x] = esp_qrcode_get_module(h, x, y) ? 1 : 0;
}
static std::string qrSvg(const std::string &data, int px) {
  s_qrSize = 0;
  esp_qrcode_config_t cfg = ESP_QRCODE_CONFIG_DEFAULT();
  cfg.display_func = qr_cb;
  cfg.max_qrcode_version = 10;
  if (esp_qrcode_generate(&cfg, data.c_str()) != ESP_OK || s_qrSize == 0) return "";
  int n = s_qrSize, quiet = 2, total = n + quiet * 2;
  std::string s = "<svg width='" + std::to_string(px) + "' height='" + std::to_string(px) + "' viewBox='0 0 " +
                  std::to_string(total) + " " + std::to_string(total) +
                  "' xmlns='http://www.w3.org/2000/svg' shape-rendering='crispEdges' style='background:#fff;border-radius:8px'>";
  s += "<rect width='" + std::to_string(total) + "' height='" + std::to_string(total) + "' fill='#fff'/>";
  for (int y = 0; y < n; y++)
    for (int x = 0; x < n; x++)
      if (s_qr[y * 64 + x])
        s += "<rect x='" + std::to_string(x + quiet) + "' y='" + std::to_string(y + quiet) +
             "' width='1' height='1' fill='#000'/>";
  s += "</svg>";
  return s;
}

// ---------- pages ----------
static const char *PAGE_HEAD =
    "<!DOCTYPE html><html lang=ja><head><meta charset=utf-8>"
    "<meta name=viewport content='width=device-width,initial-scale=1'><title>BLUETTI</title>"
    "<style>body{font-family:sans-serif;background:#11161d;color:#e8edf3;margin:16px}"
    "a.b{display:block;width:100%;padding:16px;margin:8px 0;border:0;border-radius:10px;"
    "background:#2f6fd6;color:#fff;font-size:18px;text-align:center;text-decoration:none;box-sizing:border-box}"
    "a.off{background:#5d6b7c}a{color:#8fb8ff}.s{color:#9aa7b6;font-size:14px}"
    "code{background:#263241;padding:1px 4px;border-radius:4px}h3{margin-top:24px}p{line-height:1.6}</style>"
    "</head><body>";

extern "C" void ui_event(int unit, const char *what, const char *src);
static esp_err_t h_root(httpd_req_t *req) {
  int i = ui_active_unit();
  std::string h = PAGE_HEAD;
  h += "<h2>BLUETTI</h2><p>" + sayStatus(i) + "</p>";
  if (i >= 0 && bluetti_ble_slot_valid(i)) {
    std::string q = "&st=" + std::to_string(i + 1);
    h += "<a class=b href='/api/ac?on=1" + q + "'>AC オン</a>";
    h += "<a class='b off' href='/api/ac?on=0" + q + "'>AC オフ</a>";
    h += "<a class=b href='/api/dc?on=1" + q + "'>DC オン</a>";
    h += "<a class='b off' href='/api/dc?on=0&confirm=1" + q +
         "' onclick=\"return confirm('DC をオフにしますか？')\">DC オフ</a>";
    h += "<a class=b href='/api/next'>次の号機</a>";
  }
  // every unit: the Tab5's own and the CoreS3 children's
  h += "<h3>全号機</h3>";
  for (int k = 0; k < BLUETTI_MAX_UNITS; k++) {
    if (!bluetti_ble_slot_valid(k)) continue;
    bluetti_live_t L;
    bluetti_ble_get_live(k, &L);
    std::string q = "&st=" + std::to_string(k + 1);
    h += "<p><b>" + std::to_string(k + 1) + "号機 " + modelOf(k) + "</b> " +
         (L.connected ? (L.soc >= 0 ? std::to_string(L.soc) : std::string("-")) + "% ・入力 " + std::to_string(L.acIn + L.dcIn) + "W ・出力 " +
                            std::to_string(L.acOut + L.dcOut) + "W"
                      : std::string("（つながっていません）")) +
         "<br><a href='/api/ac?on=" + (L.acOn ? "0" : "1") + q + "'>AC " + (L.acOn ? "オン → オフ" : "オフ → オン") +
         "</a> ・ <a href='/api/dc?on=" + (L.dcOn ? "0&confirm=1" : "1") + q + "'>DC " +
         (L.dcOn ? "オン → オフ" : "オフ → オン") + "</a> ・ <a href='/api/show?st=" + std::to_string(k + 1) +
         "'>Tab5 に表示</a></p>";
  }
  bool wifiOk = bluetti_wifi_state() == BW_CONNECTED;
  for (int c = 0; c < bluetti_dpc_count(); c++) {
    int num = bluetti_dpc_num(c);
    dpc_net_t net = bluetti_dpc_net(c);
    const char *ip = bluetti_dpc_ip(c);
    const bool tab = bluetti_dpc_is_tab(c);
    const std::string nm = tab ? std::string("Tab5 ") + bluetti_dpc_tag(c) : "子機" + std::to_string(num);
    h += "<h3>" + nm + (tab ? std::string() : "（bluetti" + std::to_string(num) + "）") + "</h3>";
    if (net != DPC_NET_BLE && net != DPC_NET_WIFI) {
      h += std::string("<p class=s>") + (net == DPC_NET_REPAIR ? "登録し直してください（Tab5 の 機器 > 近くの号機）" : "届いていません") +
           "</p>";
    } else {
      dpc_unit_t u[DPC_UNITS];
      int nu = bluetti_dpc_units(c, u, DPC_UNITS);
      for (int j = 0; j < nu; j++) {
        std::string q = "&c=" + std::to_string(num) + "&st=" + std::to_string(u[j].st);
        h += "<p><b>" + nm + "-" + std::to_string(u[j].st) + " " + u[j].model + "</b> " +
             (u[j].connected ? (u[j].soc >= 0 ? std::to_string(u[j].soc) : std::string("-")) + "% ・入力 " + std::to_string(u[j].acIn + u[j].dcIn) +
                                   "W ・出力 " + std::to_string(u[j].acOut + u[j].dcOut) + "W"
                             : std::string("（つながっていません）")) +
             "<br><a href='/api/ac?on=" + (u[j].ac > 0 ? "0" : "1") + q + "'>AC " +
             (u[j].ac > 0 ? "オン → オフ" : "オフ → オン") + "</a> ・ <a href='/api/dc?on=" + (u[j].dc > 0 ? "0" : "1") + q +
             "'>DC " + (u[j].dc > 0 ? "オン → オフ" : "オフ → オン") + "</a></p>";
      }
      if (nu == 0) h += "<p class=s>つながっている号機はありません</p>";
    }
    if (tab) continue;
    if (net == DPC_NET_BLE) {  // over the Bluetooth link: its own Wi-Fi rests, so its pages are here
      std::string n = std::to_string(num);
      h += "<p><a href='/child?c=" + n + "'>子機の設定・号機の追加</a> ・ <a href='/child/stats?c=" + n +
           "'>統計（24時間）</a> ・ <a href='/child/log?c=" + n + "'>ログ</a></p>";
    }
    if (wifiOk && ip[0]) {  // its Wi-Fi is on ("always on", or no Tab5 link): its own pages open too
      std::string base = std::string("http://") + ip;
      h += "<p class=s>CoreS3 のページ：<a href='" + base + "/settings'>設定</a> ・ <a href='" + base +
           "/charger'>Charger</a> ・ <a href='" + base + "/sd'>SD</a></p>";
    } else if (net == DPC_NET_BLE) {
      h += "<p class=s>子機の Wi-Fi は休んでいます（Tab5 経由）。Charger の設定と SD カードのページは、CoreS3 の Wi-Fi 画面で"
           "「常にオン」にすると開けます。</p>";
    }
  }
  h += "<p>外部照明（現在: " + (bluetti_light_get() ? "明るさ" + std::to_string(bluetti_light_get()) : std::string("消灯")) + "）</p>";
  h += "<a class='b off' href='/api/extlight?level=0'>消灯</a>";
  const int lv[] = {2, 5, 8, 10};
  const char *ln[] = {"明るさ2", "明るさ5", "明るさ8", "全灯(10)"};
  for (int k = 0; k < 4; k++)
    h += "<a class=b href='/api/extlight?level=" + std::to_string(lv[k]) + "'>" + ln[k] + "</a>";
  // external-light PWM frequency: presets + a free numeric input (100-40000 Hz)
  h += "<p>照明PWM周波数（現在: " + std::to_string(bluetti_light_get_freq()) + " Hz）</p>";
  // fine steps across 1-5 kHz (the dimming-vs-rail-droop sweet spot); the input
  // box below still takes any value 100-40000 Hz.
  const int fz[] = {1000, 1500, 2000, 2500, 3000, 3500, 4000, 4500, 5000};
  for (size_t k = 0; k < sizeof(fz) / sizeof(fz[0]); k++)
    h += "<a class=b href='/api/extfreq?hz=" + std::to_string(fz[k]) + "'>" + std::to_string(fz[k]) + "Hz</a>";
  h += "<form action='/api/extfreq' method='get' style='margin-top:8px'>"
       "<input name='hz' type='number' min='100' max='40000' step='10' value='" +
       std::to_string(bluetti_light_get_freq()) + "' style='width:7em'> "
       "<button class=b type='submit'>設定</button></form>";
  h += "<p><a href='/'>更新</a> ・ <a href='/stats'>統計</a> ・ <a href='/settings'>設定</a> ・ "
       "<a href='/sd'>SD/ログ</a> ・ <a href='/shortcuts'>Siri ショートカット</a> ・ <a href='/weather'>外気温</a></p>"
       "<script>fetch('/api/time?epoch='+Math.floor(Date.now()/1000))</script></body></html>";
  return sendHtml(req, h);
}

static esp_err_t h_shortcuts(httpd_req_t *req) {
  std::string h = PAGE_HEAD;
  h += "<h2>iPhone ショートカット</h2>";
  h += std::string("<a class=b href='") + SC_DEFAULT_URL + "'>" + SC_DEFAULT_NAME + " を追加</a>";
  h += "<p class=s>押すとショートカットアプリが開きます。「ショートカットを追加」を押してください。"
       "追加したら「Hey Siri、電源」と呼び、続けて命令を話します。</p>";
  // install QR (iCloud shortcut link) — scan with another iPhone's camera
  std::string qr = qrSvg(SC_DEFAULT_URL, 240);
  if (!qr.empty()) {
    h += "<h3>QRコードで追加</h3><div style='text-align:center'>" + qr + "</div>";
    h += "<p class=s>別の iPhone のカメラでこの QR を読み取ると、ショートカットの追加画面が開きます。</p>";
  }
  h += "<h3>自分で作る場合（「電源」ショートカットの中身）</h3><ol>"
       "<li>「テキストを音声入力」（言語：日本語）</li>"
       "<li>「URLの内容を取得」 <code>http://" + std::string(s_host[0] ? s_host : "bluetti") + ".local/api/voice?text=</code>＋「音声入力されたテキスト」</li>"
       "<li>「テキストを読み上げる」（URLの内容）</li></ol>"
       "<p>「Hey Siri、電源」→ 続けて「1号機」〜「13号機」「次の号機」「残量」「AC オン」「AC オフ」「DC オン」「DC オフ」、"
       "外部照明の「明るさ0」〜「明るさ10」（0で消灯）のどれかで答えます。AC / DC は画面に表示中の号機を操作します。"
       "音声での DC オフは確認なしで実行します。</p>"
       "<p><a href='/'>戻る</a></p></body></html>";
  return sendHtml(req, h);
}

// ---------- API handlers ----------
// ?c=<child number>&st=<its unit>: a unit on a CoreS3 child, sent over the link (or its Wi-Fi)
static int childOf(httpd_req_t *req) {
  int c = argInt(req, "c", 0);
  for (int k = 0; c > 0 && k < bluetti_dpc_count(); k++)
    if (bluetti_dpc_num(k) == c) return k;
  return c > 0 ? -2 : -1;
}
static esp_err_t childCmd(httpd_req_t *req, int k, int which) {  // 0 AC, 1 DC, 2 LED
  if (k < 0) return sendText(req, "その子機は登録されていません");
  int st = argInt(req, "st", 1);
  bool ok = which == 2 ? bluetti_dpc_led(k, st, argInt(req, "m", 0))
                       : bluetti_dpc_switch(k, st, which == 0, argInt(req, "on", 0) != 0);
  char t[96];
  snprintf(t, sizeof t, ok ? "%s に送りました" : "%s に送れません（つながっていないか、送信中です）", childName(k * 100 + st).c_str());
  return sendText(req, t);
}
static esp_err_t h_ac(httpd_req_t *req) {
  if (!hasArg(req, "on")) return sendText(req, "on=1 か on=0 を付けてください");
  if (int k = childOf(req); k != -1) return childCmd(req, k, 0);
  return sendText(req, setOutput(webSlot(req), true, argInt(req, "on", 0) ? 1 : 0, true));
}
static esp_err_t h_dc(httpd_req_t *req) {
  if (!hasArg(req, "on")) return sendText(req, "on=1 か on=0 を付けてください");
  if (int k = childOf(req); k != -1) return childCmd(req, k, 1);
  char c[4];
  bool conf = qarg(req, "confirm", c, sizeof c) && c[0] == '1';
  return sendText(req, setOutput(webSlot(req), false, argInt(req, "on", 0) ? 1 : 0, conf));
}
static esp_err_t h_led(httpd_req_t *req) {
  if (int k = childOf(req); k != -1) return childCmd(req, k, 2);
  return sendText(req, setLedMode(webSlot(req), argInt(req, "m", 0)));
}
static esp_err_t h_extlight(httpd_req_t *req) {
  int lvl;
  if (hasArg(req, "on"))
    lvl = argInt(req, "on", 0) ? s_extLast : 0;
  else
    lvl = argInt(req, "level", 0);
  return sendText(req, extLightMsg(lvl));
}
static esp_err_t h_extfreq(httpd_req_t *req) {
  if (!hasArg(req, "hz")) return sendText(req, "hz=数値 を付けてください（100〜40000）");
  bluetti_light_set_freq(argInt(req, "hz", 1000));
  char m[64];
  snprintf(m, sizeof m, "照明PWM周波数を %d Hz にしました", bluetti_light_get_freq());
  return sendText(req, m);
}
static esp_err_t h_say(httpd_req_t *req) { return sendText(req, sayStatus(webSlot(req))); }
static esp_err_t h_status(httpd_req_t *req) {
  httpd_resp_set_type(req, "application/json");
  std::string j = statusJson(webSlot(req));
  return httpd_resp_send(req, j.c_str(), j.size());
}
static esp_err_t h_next(httpd_req_t *req) {
  int to = ui_next_unit();
  if (to < 0) return sendText(req, "機器が登録されていません");
  return sendText(req, (to >= 1000 ? childName(to - 1000) : stationName(to)) + " を表示しました");
}
static esp_err_t h_show(httpd_req_t *req) {
  int i = webSlot(req);
  if (i == -2 || i < 0 || !bluetti_ble_slot_valid(i)) return sendText(req, "その号機は登録されていません");
  ui_set_active_unit(i);
  return sendText(req, stationName(i) + " を表示しました");
}
static esp_err_t h_voice(httpd_req_t *req) {
  char t[256] = {0};
  qarg(req, "text", t, sizeof t);
  char c[4];
  bool conf = qarg(req, "confirm", c, sizeof c) && c[0] == '1';
  s_src = "Siri";
  std::string ans = voiceCommand(t, conf);
  s_src = "web";
  return sendText(req, ans);
}
static esp_err_t h_time(httpd_req_t *req) {
  long e = (long)argInt(req, "epoch", 0);  // note: argInt is int; epoch fits for now
  if (e > 1700000000L) ui_set_clock_epoch(e);
  return sendText(req, "ok");
}

// ---------- a CoreS3 child's settings, log and 24 h graph, over the Bluetooth link ----------
static std::string escHtml(const char *t) {
  std::string o;
  for (; *t; t++) {
    if (*t == '<') o += "&lt;";
    else if (*t == '>') o += "&gt;";
    else if (*t == '&') o += "&amp;";
    else if (*t == '\'') o += "&#39;";
    else if (*t == '"') o += "&quot;";
    else o += *t;
  }
  return o;
}
static std::string encUrl(const char *t) {
  std::string o;
  char b[4];
  for (; *t; t++) {
    unsigned char c = (unsigned char)*t;
    if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') o += (char)c;
    else { snprintf(b, sizeof b, "%%%02X", c); o += b; }
  }
  return o;
}
static esp_err_t childOff(httpd_req_t *req) {
  return sendHtml(req, std::string(PAGE_HEAD) + "<h2>子機</h2><p>この子機と Bluetooth でつながっていません。少し待ってから開き直してください。</p>"
                       "<p><a href='/'>戻る</a></p></body></html>");
}
// one request to the child; true when it answered "ok"
static bool childDo(int k, const char *path, std::string &msg) {
  if (!bluetti_dpc_cmd(k, path)) { msg = "送れません（ほかの操作の送信中か、つながっていません）"; return false; }
  for (int t = 0; t < 90; t++) {
    vTaskDelay(pdMS_TO_TICKS(100));
    const char *m = bluetti_dpc_switch_msg();
    if (!strcmp(m, "sending...")) continue;
    if (!strcmp(m, "sent")) { msg = "変更しました"; return true; }
    msg = !strcmp(m, "full") ? "子機の登録がいっぱいです" : std::string("子機の返事：") + escHtml(m);
    return false;
  }
  msg = "子機の返事がありません";
  return false;
}
// /child?c=<child number>  a = what to do (none = show)
static esp_err_t h_child(httpd_req_t *req) {
  int k = childOf(req);
  if (k < 0 || bluetti_dpc_is_tab(k) || bluetti_dpc_net(k) != DPC_NET_BLE) return childOff(req);
  const std::string num = std::to_string(bluetti_dpc_num(k)), me = "/child?c=" + num;
  char a[12] = "", path[320] = "";
  std::string msg;
  if (qarg(req, "a", a, sizeof a) && a[0]) {
    const std::string act = a;
    int v = argInt(req, "v", 0), st = argInt(req, "st", 0);
    if (act == "lang" || act == "look" || act == "touch" || act == "bright" || act == "vol")
      snprintf(path, sizeof path, "/api/setui?%s=%d", a, v);
    else if (act == "sbac" || act == "sbdc") snprintf(path, sizeof path, "/api/setsb?st=%d&%s=%d", st, a + 2, v);
    else if (act == "del") snprintf(path, sizeof path, "/api/del?st=%d", st);
    else if (act == "fw") snprintf(path, sizeof path, "/api/fw?a=apply");
    else if (act == "reg") {
      char ad[24] = "";
      qarg(req, "addr", ad, sizeof ad);  // aa:bb:.. as it stands in the link
      for (char *q = ad; *q; q++)
        if (!isxdigit((unsigned char)*q) && *q != ':') *q = 0;
      snprintf(path, sizeof path, "/api/reg?addr=%s", encUrl(ad).c_str());
    } else if (act == "wifi") {
      std::string p = "/api/setwifi?s1=" + encUrl(bluetti_wifi_saved(0)) + "&p1=" + encUrl(bluetti_wifi_saved_pass(0)) +
                      "&s2=" + encUrl(bluetti_wifi_saved(1)) + "&p2=" + encUrl(bluetti_wifi_saved_pass(1)) +
                      "&pref=" + std::to_string(bluetti_wifi_mode_child());
      if (p.size() < sizeof path) snprintf(path, sizeof path, "%s", p.c_str());
      else msg = "Wi-Fi の名前かパスワードが長すぎます";
    } else if (act == "log") {
      char nick[32] = "";
      bluetti_logsend_nick(nick, sizeof nick);
      snprintf(path, sizeof path, "/api/setlog?nick=%s&auto=%d", encUrl(nick).c_str(), bluetti_logsend_auto() ? 1 : 0);
    }
    if (path[0]) {
      bool ok = childDo(k, path, msg);
      if (ok && act == "fw") msg = "更新を始めました。子機の Wi-Fi が入り、号機は約3分止まります。終わると自動で再起動します。";
    }
  }
  static EXT_RAM_BSS_ATTR dpc_cfg_t c;
  bluetti_dpc_cfg_request(k);
  bool have = false;
  for (int t = 0; t < 50 && !have; t++) {
    vTaskDelay(pdMS_TO_TICKS(100));
    have = bluetti_dpc_cfg(k, &c) && !c.loading;
  }
  if (!have && !bluetti_dpc_cfg(k, &c)) return childOff(req);
  std::string h = PAGE_HEAD;
  h += "<h2>子機" + num + " の設定</h2><p class=s>CoreS3 " + escHtml(bluetti_dpc_version(k)) + "・Bluetooth で変更します</p>";
  if (msg.size()) h += "<p><b>" + msg + "</b></p>";
  auto pick = [&](const char *title, const char *key, int now, std::initializer_list<const char *> names) {
    h += std::string("<p>") + title + "：";
    int i = 0;
    for (const char *n : names) {
      if (i) h += " ・ ";
      if (i == now) h += std::string("<b>") + n + "</b>";
      else h += "<a href='" + me + "&a=" + key + "&v=" + std::to_string(i) + "'>" + n + "</a>";
      i++;
    }
    h += "</p>";
  };
  h += "<h3>画面と音</h3>";
  pick("言葉", "lang", c.lang & 1, {"日本語", "英語"});
  pick("画面の色", "look", c.look, {"標準", "くっきり文字", "白背景"});
  pick("タッチの感度", "touch", c.touch, {"標準", "低め", "もっと低く"});
  pick("明るさ", "bright", c.bright, {"自動", "明るい", "暗い"});
  if (c.vol >= 0) {
    h += "<p>音量：<b>" + std::string(c.vol ? std::to_string(c.vol) : "消音") + "</b>";
    if (c.vol > 0) h += " ・ <a href='" + me + "&a=vol&v=" + std::to_string(c.vol - 1) + "'>下げる</a>";
    if (c.vol < 10) h += " ・ <a href='" + me + "&a=vol&v=" + std::to_string(c.vol + 1) + "'>上げる</a>";
    h += "</p>";
  }
  h += "<h3>号機（" + std::to_string(c.nu) + " / " + std::to_string(c.limit) + "）</h3>"
       "<p class=s>Tab5 とつながっている間、子機が同時につなげる号機は7台までです。</p>";
  for (int j = 0; j < c.nu; j++) {
    const dpc_cfg_unit_t &u = c.u[j];
    std::string s = "&st=" + std::to_string(u.st);
    auto pm = [&](const char *key, int w) {
      return std::to_string(w) + "W（<a href='" + me + "&a=" + key + s + "&v=" + std::to_string(w > 0 ? w - 1 : 0) +
             "'>−</a> / <a href='" + me + "&a=" + key + s + "&v=" + std::to_string(w < 99 ? w + 1 : 99) + "'>＋</a>）";
    };
    h += "<p><b>" + std::to_string(u.st) + "号機 " + escHtml(u.name) + "</b> " + std::to_string(u.cap) + "Wh<br>待機電力 AC " +
         pm("sbac", u.sbac) + " DC " + pm("sbdc", u.sbdc) + " ・ <a href='" + me + "&a=del" + s +
         "' onclick=\"return confirm('この号機の登録を子機から削除しますか？')\">削除</a></p>";
  }
  if (!strcmp(a, "near")) {
    static EXT_RAM_BSS_ATTR dpc_near_t n;
    bool got = false;
    for (int t = 0; t < 8 && !(got && n.n); t++) {  // the child listens anew: give it a few seconds
      bluetti_dpc_near_request(k);
      vTaskDelay(pdMS_TO_TICKS(1200));
      got = bluetti_dpc_near_list(k, &n);
    }
    h += "<h3>子機に聞こえている号機</h3>";
    if (got && n.full) h += "<p>登録がいっぱいです。先に1台削除してください。</p>";
    for (int i = 0; got && i < n.n; i++)
      h += "<p>" + escHtml(n.name[i]) + "（" + std::to_string(n.rssi[i]) + " dBm）" +
           (n.full ? std::string("") : " <a href='" + me + "&a=reg&addr=" + escHtml(n.addr[i]) + "'>追加する</a>") + "</p>";
    if (!got || !n.n) h += "<p>見つかりません。号機の電源と、ほかの機器につながっていないかを見てください。</p>";
    h += "<a class=b href='" + me + "&a=near'>もう一度探す</a>";
  } else if (c.nu < c.limit) {
    h += "<a class=b href='" + me + "&a=near'>号機を追加（近くの号機を探す）</a>";
  }
  h += "<h3>この Tab5 から写す</h3><p>Wi-Fi：" + escHtml(c.ssid1[0] ? c.ssid1 : "-") + (c.ssid2[0] ? " / " + escHtml(c.ssid2) : std::string()) +
       " ・ <a href='" + me + "&a=wifi'>Tab5 の Wi-Fi を写す</a></p><p>ログの名前：" + escHtml(c.nick[0] ? c.nick : "-") +
       (c.autoSend ? "（自動送信オン）" : "") + " ・ <a href='" + me + "&a=log'>Tab5 の名前と自動送信を写す</a></p>";
  h += "<h3>更新</h3><p>今の版：" + escHtml(bluetti_dpc_version(k)) + "</p><a class=b href='" + me +
       "&a=fw' onclick=\"return confirm('子機を最新の版に更新しますか？ 号機は約3分止まります')\">CoreS3 を更新（Wi-Fi）</a>";
  h += "<p><a href='/child/stats?c=" + num + "'>統計（24時間）</a> ・ <a href='/child/log?c=" + num + "'>ログ</a> ・ <a href='" + me +
       "'>更新</a> ・ <a href='/'>戻る</a></p></body></html>";
  return sendHtml(req, h);
}
static esp_err_t h_childlog(httpd_req_t *req) {
  int k = childOf(req);
  if (k < 0 || bluetti_dpc_is_tab(k) || bluetti_dpc_net(k) != DPC_NET_BLE) return childOff(req);
  bluetti_dpc_logs_fetch(25000);
  const char *p = nullptr;
  int n = bluetti_dpc_log_get(k, &p);
  if (n <= 0) return sendText(req, "子機のログを読めませんでした（CoreS3 が 2026-12-23j より古い版かもしれません）");
  httpd_resp_set_type(req, "text/plain; charset=utf-8");
  return httpd_resp_send(req, p, n);
}
static esp_err_t h_childstats(httpd_req_t *req) {
  int k = childOf(req);
  if (k < 0 || bluetti_dpc_is_tab(k) || bluetti_dpc_net(k) != DPC_NET_BLE) return childOff(req);
  const std::string num = std::to_string(bluetti_dpc_num(k));
  static EXT_RAM_BSS_ATTR dpc_unit_t u[DPC_UNITS];
  int nu = bluetti_dpc_units(k, u, DPC_UNITS), st = argInt(req, "st", nu ? u[0].st : 0);
  std::string h = PAGE_HEAD;
  h += "<h2>子機" + num + " の統計（今日）</h2><p>";
  for (int j = 0; j < nu; j++) {
    std::string n = std::to_string(u[j].st) + "号機 " + escHtml(u[j].model);
    h += std::string(j ? " ・ " : "") +
         (u[j].st == st ? "<b>" + n + "</b>" : "<a href='/child/stats?c=" + num + "&st=" + std::to_string(u[j].st) + "'>" + n + "</a>");
  }
  h += "</p>";
  time_t now = time(nullptr);
  struct tm tn;
  localtime_r(&now, &tn);
  static EXT_RAM_BSS_ATTR dpc_stats_t s;
  bool ok = false;
  if (st > 0 && tn.tm_year > 100) {
    bluetti_dpc_stats_drop();
    bluetti_dpc_stats_request(k * 100 + st, 0, tn.tm_year + 1900, tn.tm_mon + 1, tn.tm_mday);
    for (int t = 0; t < 150 && !ok; t++) {
      vTaskDelay(pdMS_TO_TICKS(100));
      ok = bluetti_dpc_stats(&s) && s.code == k * 100 + st && s.period == 0;
      if (!ok && !s.loading) break;
    }
  }
  float top = 1, ti = 0, to = 0;
  if (ok)
    for (int i = 0; i < 24 && i < s.n; i++) {
      top = std::max(top, std::max(s.in[i], s.out[i]));
      ti += s.in[i];
      to += s.out[i];
    }
  if (!ok || ti + to <= 0) {
    h += "<p>今日の記録がありません。子機の記録には CoreS3 の SD カードが必要です。</p>";
  } else {
    char t[200];
    snprintf(t, sizeof t, "<p>入力 %.0f Wh ・ 出力 %.0f Wh（<span style='color:#3ddc97'>■</span> 入力 <span style='color:#ffb547'>■</span> 出力）</p>", ti, to);
    h += t;
    h += "<svg viewBox='0 0 480 190' style='width:100%'>";
    for (int i = 0; i < 24 && i < s.n; i++) {
      float hi = s.in[i] * 150 / top, ho = s.out[i] * 150 / top;
      snprintf(t, sizeof t, "<rect x=%d y=%.1f width=8 height=%.1f fill='#3ddc97'/><rect x=%d y=%.1f width=8 height=%.1f fill='#ffb547'/>",
               i * 20 + 1, 165 - hi, hi, i * 20 + 10, 165 - ho, ho);
      h += t;
      if (i % 3 == 0) {
        snprintf(t, sizeof t, "<text x=%d y=183 font-size=12 fill='#9aa7b6'>%d</text>", i * 20 + 2, i);
        h += t;
      }
    }
    snprintf(t, sizeof t, "<text x=2 y=11 font-size=12 fill='#9aa7b6'>%.0f Wh</text></svg>", top);
    h += t;
  }
  h += "<p><a href='/child?c=" + num + "'>子機の設定</a> ・ <a href='/'>戻る</a></p></body></html>";
  return sendHtml(req, h);
}

// /stats — per-unit status table
static esp_err_t h_stats(httpd_req_t *req) {
  std::string h = PAGE_HEAD;
  h += "<h2>統計 / 状態</h2><table border=1 cellpadding=6 style='border-collapse:collapse;width:100%'>";
  h += "<tr><td>号機</td><td>SOC</td><td>残量Wh</td><td>容量Wh</td><td>IN W</td><td>OUT W</td></tr>";
  for (int i = 0; i < BLUETTI_MAX_UNITS; i++) {
    if (!bluetti_ble_slot_valid(i)) continue;
    bluetti_live_t L;
    bluetti_ble_get_live(i, &L);
    float rem = ui_remwh(i);
    int cap = bluetti_ble_slot_cap_wh(i);
    h += "<tr><td>" + stationName(i) + "</td><td>" + (L.soc >= 0 ? std::to_string(L.soc) : std::string("-")) + "%</td><td>" +
         (rem >= 0 ? std::to_string((int)rem) : std::string("-")) + "</td><td>" + std::to_string(cap) +
         "</td><td>" + std::to_string(L.acIn + L.dcIn) + "</td><td>" + std::to_string(L.acOut + L.dcOut) +
         "</td></tr>";
  }
  h += "</table><p><a href='/sd'>SD / ログ</a> ・ <a href='/settings'>設定</a> ・ <a href='/'>戻る</a></p></body></html>";
  return sendHtml(req, h);
}

// /settings — read-only view (edit on the device)
static esp_err_t h_settings(httpd_req_t *req) {
  std::string h = PAGE_HEAD;
  h += "<h2>設定（表示のみ）</h2><p class=s>編集は本体の設定画面で行ってください。</p>";
  h += "<table border=1 cellpadding=6 style='border-collapse:collapse;width:100%'>";
  h += "<tr><td>号機</td><td>容量Wh</td><td>AC待機W</td><td>DC待機W</td></tr>";
  for (int i = 0; i < BLUETTI_MAX_UNITS; i++) {
    if (!bluetti_ble_slot_valid(i)) continue;
    h += "<tr><td>" + stationName(i) + "</td><td>" + std::to_string(bluetti_ble_slot_cap_wh(i)) + "</td><td>" +
         std::to_string(bluetti_ble_slot_sb_ac(i)) + "</td><td>" + std::to_string(bluetti_ble_slot_sb_dc(i)) +
         "</td></tr>";
  }
  h += "</table><p><a href='/'>戻る</a></p></body></html>";
  return sendHtml(req, h);
}

// /sd — list CSV logs with download links
static esp_err_t h_sd(httpd_req_t *req) {
  std::string h = PAGE_HEAD;
  h += "<h2>SD / ログ</h2>";
  h += "<p><b><a href='/logs.zip'>ログをまとめて ZIP で保存</a></b> — 開発者に送るときはこれ1つで足ります。Bluetooth でつながっている子機のログも入ります。</p>";
  h += "<p><b><a href='/connlog'>接続ログ (BLE connection log)</a></b> — "
       "機器への接続を試みた後に開くと、接続処理のどこで止まったかが分かります。</p>";
  if (bluetti_obd_enabled())
    h += "<p><b><a href='/obd'>プリウス（OBD-II）</a></b> — ハイブリッド電池の14ブロック電圧、SOC、温度。</p>";
  DIR *d = opendir(SD_ROOT);
  if (!d) {
    h += "<p>SD カードがありません。</p>";
  } else {
    closedir(d);
    // Grouped by kind, each group in name order (dates / numbers ascending).
    struct Ent { int kind; std::string name; long kb; };
    std::vector<Ent> ents;
    struct dirent *e;
    for (const char *dir : {SD_DATA, SD_SHOTS, SD_LOGS, SD_ROOT}) {
    if (!(d = opendir(dir))) continue;
    while ((e = readdir(d)) != nullptr) {
      size_t L = strlen(e->d_name);
      bool isCsv = L >= 5 && strcasecmp(e->d_name + L - 4, ".csv") == 0;  // *.csv (any case)
      bool isBoot = strcasecmp(e->d_name, "boot.txt") == 0 ||              // restart history
                    strcasecmp(e->d_name, "events.txt") == 0;             // operation history
      bool isDump = strncasecmp(e->d_name, "regdump", 7) == 0 && L >= 5 &&
                    strcasecmp(e->d_name + L - 4, ".txt") == 0;           // register survey
      bool isFlog = strncasecmp(e->d_name, "flog", 4) == 0 && L >= 5 &&
                    strcasecmp(e->d_name + L - 4, ".txt") == 0;           // frame-logger diagnostic
      bool isShot = strncasecmp(e->d_name, "scr", 3) == 0 && L >= 5 &&
                    strcasecmp(e->d_name + L - 4, ".bmp") == 0;           // screenshot (status bar hold)
      if (strcasecmp(e->d_name, "obdlog.txt") == 0 || strcasecmp(e->d_name, "obdlog1.txt") == 0) isDump = true;  // Prius / OBD-II log
      bool isDay = isCsv && L == 12 && isdigit((unsigned char)e->d_name[0]);  // YYYYMMDD.CSV
      int kind = isDay ? 0 : isCsv ? 1 : isShot ? 2 : isBoot ? 3 : isDump ? 4 : isFlog ? 5 : -1;
      if (kind < 0) continue;
      char full[300];
      snprintf(full, sizeof(full), "%s/%s", dir, e->d_name);
      struct stat st;
      long kb = (stat(full, &st) == 0) ? (long)(st.st_size / 1024) : 0;
      ents.push_back({kind, e->d_name, kb});
    }
    closedir(d);
    }
    for (const std::string &nm : sd_day_files()) {  // DATA/YYYY/MM/YYYYMMDD.CSV
      char full[300];
      sd_path(full, sizeof(full), nm.c_str());
      struct stat st;
      ents.push_back({0, nm, (stat(full, &st) == 0) ? (long)(st.st_size / 1024) : 0});
    }
    std::sort(ents.begin(), ents.end(), [](const Ent &x, const Ent &y) {
      if (x.kind != y.kind) return x.kind < y.kind;
      return strcasecmp(x.name.c_str(), y.name.c_str()) < 0;
    });
    static const char *const title[6] = {"1分ごとの記録（日付順）", "その他の記録（CSV）", "スクリーンショット",
                                         "起動・操作の履歴", "レジスタ調査", "通信の記録（FLOG）"};
    int count = 0, cur = -1;
    for (const Ent &x : ents) {
      if (x.kind != cur) {
        if (cur >= 0) h += "</ul>";
        cur = x.kind;
        h += std::string("<h3>") + title[cur] + "</h3><ul>";
      }
      h += "<li><a href='/sd/file?name=" + x.name + "'>" + x.name + "</a>  (" + std::to_string(x.kb) + " KB)</li>";
      count++;
    }
    if (cur >= 0) h += "</ul>";
    if (!count) h += "<p>ログファイルはまだありません。</p>";
  }
  // register survey: start it from here, then download REGDUMPn.TXT above
  h += "<h2>レジスタ調査（他機種の対応用）</h2>";
  int pct = 0;
  int ds = bluetti_ble_dump_state(&pct);
  if (ds == 1) {
    h += "<p>調査中… " + std::to_string(pct) + "%（数分かかります。このページを再読み込みすると進み具合が更新されます）</p>";
    h += "<p><a href='/api/dump?stop=1'>中止する</a></p>";
  } else {
    if (ds == 2) h += "<p>調査が終わりました。上の一覧の REGDUMP のファイルを保存して送ってください。</p>";
    if (ds == 3) h += "<p>SD カードに書き込めませんでした。SD カードを確認してください。</p>";
    if (ds == 4) h += "<p>調査が途中で止まりました（中止または接続切れ）。途中までのファイルは残っています。</p>";
    h += "<p>表示中の号機のレジスタ 0〜7999（AC200L など旧世代機は 0〜299 と 3000〜3099）を読み取り専用で読み、"
         "SD カードに保存します。数分かかり（旧世代機は十数秒）、その間ほかの号機の表示は更新されません。</p>";
    h += "<p><a href='/api/dump'>表示中の号機で調査を始める</a></p>";
  }
  // temperature sampling log (AC200L etc.)
  h += "<h2>温度サンプリングログ（AC200L・AC60 など旧世代機）</h2>";
  int tl = 0;
  int ts = bluetti_ble_templog_state(&tl);
  if (ts >= 0) {
    h += "<p>記録中：" + std::to_string(ts + 1) + "号機 → TEMPLOG" + std::to_string(ts + 1) + ".CSV（" +
         std::to_string(tl) + " 行、約5秒ごと）</p>";
    h += "<p><a href='/api/templog?stop=1'>記録を止める</a></p>";
  } else {
    h += "<p>表示中の号機の温度候補レジスタと、SOC・出力・パック電圧/電流を約5秒ごとに SD カードの TEMPLOGn.CSV に"
         "追記します（AC200L 系：R41・R89・R91・R95・R97・R121〜R123、AC60 系：R6007・R6115〜R6117・R6120・R6121・R6305）。"
         "ファンが回ったり止まったりする間の変化を見て、インバーター温度とパック温度を見分けるためのものです。</p>";
    h += "<p><a href='/api/templog'>表示中の号機で記録を始める</a></p>";
  }
  h += "<p><a href='/stats'>統計</a> ・ <a href='/'>戻る</a></p></body></html>";
  return sendHtml(req, h);
}

// /api/templog — start (or ?stop=1) the temperature sampling log of one unit
static esp_err_t h_templog(httpd_req_t *req) {
  char v[8];
  std::string h = PAGE_HEAD;
  if (qarg(req, "stop", v, sizeof v)) {
    bluetti_ble_templog_stop();
    h += "<p>温度ログの記録を止めました。</p>";
  } else if (bluetti_ble_templog_start(webSlot(req))) {
    h += "<p>温度ログの記録を始めました。止めるまで約5秒ごとに追記します。</p>";
  } else {
    h += "<p>始められませんでした。表示中の号機が接続済みの旧世代機（AC200L・AC60 など）か確認してください。</p>";
  }
  h += "<p><a href='/sd'>SD / ログ に戻る</a></p></body></html>";
  return sendHtml(req, h);
}

// /api/dump — start (or ?stop=1) the read-only register survey of one unit
static esp_err_t h_dump(httpd_req_t *req) {
  char v[8];
  std::string h = PAGE_HEAD;
  if (qarg(req, "stop", v, sizeof v)) {
    bluetti_ble_dump_stop();
    h += "<p>調査を中止しました。</p>";
  } else if (bluetti_ble_dump_start(webSlot(req))) {
    h += "<p>レジスタ調査を始めました。数分かかります。終わるまで本体のボタンには触れないでください。</p>";
  } else {
    h += "<p>始められませんでした。号機が接続されているか、すでに調査中でないか確認してください。</p>";
  }
  h += "<p><a href='/sd'>SD / ログ に戻る</a></p></body></html>";
  return sendHtml(req, h);
}

// /sd/file?name=... — download one log file
static esp_err_t h_sdfile(httpd_req_t *req) {
  char name[64] = {0};
  if (!qarg(req, "name", name, sizeof(name))) return sendText(req, "name required");
  size_t L = strlen(name);
  bool csv = L >= 5 && strcasecmp(name + L - 4, ".csv") == 0;
  bool boot = strcasecmp(name, "boot.txt") == 0 ||  // restart / operation history, shown in the browser
              strcasecmp(name, "events.txt") == 0;
  bool dump = strncasecmp(name, "regdump", 7) == 0 && L >= 5 && strcasecmp(name + L - 4, ".txt") == 0;
  bool flog = strncasecmp(name, "flog", 4) == 0 && L >= 5 && strcasecmp(name + L - 4, ".txt") == 0;
  bool shot = strncasecmp(name, "scr", 3) == 0 && L >= 5 && strcasecmp(name + L - 4, ".bmp") == 0;
  if (strcasecmp(name, "obdlog.txt") == 0 || strcasecmp(name, "obdlog1.txt") == 0) dump = true;  // Prius / OBD-II log: plain text
  if (strstr(name, "..") || strchr(name, '/') || strchr(name, '\\') || (!csv && !boot && !dump && !flog && !shot))
    return sendText(req, "bad name");
  char full[300];
  sd_path(full, sizeof(full), name);
  FILE *f = fopen(full, "rb");
  if (!f) {
    httpd_resp_set_status(req, "404 Not Found");
    return httpd_resp_sendstr(req, "not found");
  }
  char disp[96];
  if (boot) {
    httpd_resp_set_type(req, "text/plain; charset=utf-8");  // open in the browser
  } else if (shot) {
    httpd_resp_set_type(req, "image/bmp");  // shown in the browser; save it from there
    snprintf(disp, sizeof(disp), "inline; filename=%s", name);
    httpd_resp_set_hdr(req, "Content-Disposition", disp);
  } else {
    httpd_resp_set_type(req, (dump || flog) ? "text/plain; charset=utf-8" : "text/csv; charset=utf-8");
    snprintf(disp, sizeof(disp), "attachment; filename=%s", name);
    httpd_resp_set_hdr(req, "Content-Disposition", disp);
  }
  char buf[2048];  // a 1.8 MB screenshot goes out in fewer chunks
  size_t r;
  while ((r = fread(buf, 1, sizeof(buf), f)) > 0) {
    if (httpd_resp_send_chunk(req, buf, r) != ESP_OK) break;
  }
  fclose(f);
  httpd_resp_send_chunk(req, nullptr, 0);
  return ESP_OK;
}

// ---- data API for a PC analyzer (collects the 1-minute records over Wi-Fi) ----
// /api/info  -> {"version":..., "columns":..., "units":[{"n":1,"name":..,"model":..}]}
// /api/days  -> {"days":[{"d":"20261221","size":12345},...]}  (oldest first)
// /api/csv?d=20261221[&from=BYTES] -> that day's CSV from byte BYTES on (the
//    header line is the first line of the file); X-File-Size = the whole size,
//    so an analyzer can fetch only what was added since last time.
// Read only. Never the settings backup.
static void jsonStr(std::string &o, const char *s) {
  o += '"';
  for (; *s; s++) {
    unsigned char c = (unsigned char)*s;
    if (c == '"' || c == '\\') { o += '\\'; o += (char)c; }
    else if (c < 32) o += ' ';
    else o += (char)c;
  }
  o += '"';
}
static esp_err_t sendJson(httpd_req_t *req, const std::string &j) {
  httpd_resp_set_type(req, "application/json");
  httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
  return httpd_resp_send(req, j.data(), j.size());
}
static esp_err_t h_apiinfo(httpd_req_t *req) {
  std::string j = "{\"version\":";
  jsonStr(j, bluetti_ota_version());
  j += ",\"columns\":\"time,unit,model,soc,ac_in,dc_in,ac_out,dc_out,pack_v,pack_a,temp_c,rem_wh\",\"units\":[";
  bool first = true;
  for (int i = 0; i < BLUETTI_MAX_UNITS; i++) {
    if (!bluetti_ble_slot_valid(i)) continue;
    char nm[24] = "";
    bluetti_ble_slot_name(i, nm, sizeof(nm));
    bluetti_live_t L;
    bluetti_ble_get_live(i, &L);
    char head[16];
    snprintf(head, sizeof(head), "%s{\"n\":%d,", first ? "" : ",", i + 1);
    j += head;
    j += "\"name\":"; jsonStr(j, nm);
    j += ",\"model\":"; jsonStr(j, L.model);
    j += L.connected ? ",\"connected\":true}" : ",\"connected\":false}";
    first = false;
  }
  // CoreS3 children on this Wi-Fi: the PC app collects their own records from them
  j += "],\"children\":[";
  first = true;
  for (int c = 0; c < bluetti_dpc_count(); c++) {
    const char *ip = bluetti_dpc_ip(c);
    if (!ip[0] || bluetti_dpc_num(c) <= 0) continue;
    char e[96];
    snprintf(e, sizeof(e), "%s{\"num\":%d,\"id\":\"%s\",\"ip\":\"%s\"}", first ? "" : ",", bluetti_dpc_num(c),
             bluetti_dpc_id(c), ip);
    j += e;
    first = false;
  }
  j += "]}";
  return sendJson(req, j);
}
static esp_err_t h_apidays(httpd_req_t *req) {
  std::vector<std::string> days = sd_day_files();
  std::sort(days.begin(), days.end());
  std::string j = "{\"days\":[";
  for (size_t i = 0; i < days.size(); i++) {
    char full[64], e[64];
    sd_path(full, sizeof(full), days[i].c_str());
    struct stat st;
    long sz = stat(full, &st) == 0 ? (long)st.st_size : 0;
    snprintf(e, sizeof(e), "%s{\"d\":\"%.8s\",\"size\":%ld}", i ? "," : "", days[i].c_str(), sz);
    j += e;
  }
  j += "]}";
  return sendJson(req, j);
}
static esp_err_t h_apicsv(httpd_req_t *req) {
  char d[16] = "", fr[16] = "";
  if (!qarg(req, "d", d, sizeof(d)) || strlen(d) != 8) return sendText(req, "d=YYYYMMDD required");
  for (int i = 0; i < 8; i++)
    if (!isdigit((unsigned char)d[i])) return sendText(req, "bad d");
  long from = qarg(req, "from", fr, sizeof(fr)) ? atol(fr) : 0;
  char name[16], full[64];
  snprintf(name, sizeof(name), "%s.CSV", d);
  sd_path(full, sizeof(full), name);
  struct stat st;
  FILE *f = stat(full, &st) == 0 ? fopen(full, "rb") : nullptr;
  if (!f) {
    httpd_resp_set_status(req, "404 Not Found");
    return httpd_resp_sendstr(req, "not found");
  }
  char sz[24];
  snprintf(sz, sizeof(sz), "%ld", (long)st.st_size);
  httpd_resp_set_type(req, "text/csv; charset=utf-8");
  httpd_resp_set_hdr(req, "X-File-Size", sz);
  httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
  httpd_resp_set_hdr(req, "Access-Control-Expose-Headers", "X-File-Size");
  if (from > 0 && from <= (long)st.st_size) fseek(f, from, SEEK_SET);
  else if (from > (long)st.st_size) fseek(f, 0, SEEK_END);
  char buf[2048];
  size_t r;
  while ((r = fread(buf, 1, sizeof(buf), f)) > 0)
    if (httpd_resp_send_chunk(req, buf, r) != ESP_OK) break;
  fclose(f);
  httpd_resp_send_chunk(req, nullptr, 0);
  return ESP_OK;
}

// /logs.zip — every log a tester would send, in one ZIP, built on the fly.
static bool zipToHttp(void *ctx, const void *p, size_t n) {
  return httpd_resp_send_chunk((httpd_req_t *)ctx, (const char *)p, n) == ESP_OK;
}
static esp_err_t h_logszip_body(httpd_req_t *req);
static esp_err_t h_logszip(httpd_req_t *req) {  // full speed while the ZIP is made and sent
  bluetti_power_job(true);
  esp_err_t r = h_logszip_body(req);
  bluetti_power_job(false);
  return r;
}
static esp_err_t h_logszip_body(httpd_req_t *req) {
  char disp[96], stamp[24] = "logs";
  time_t now = time(nullptr);
  struct tm tn;
  if (localtime_r(&now, &tn) && tn.tm_year > 100) strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M", &tn);
  snprintf(disp, sizeof(disp), "attachment; filename=displayplus-%s.zip", stamp);
  httpd_resp_set_type(req, "application/zip");
  httpd_resp_set_hdr(req, "Content-Disposition", disp);
  ZipW z;
  z.sink = zipToHttp;
  z.ctx = req;
  char *cl = (char *)heap_caps_malloc(4096, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);  // not internal RAM
  int n = cl ? bluetti_ble_conn_log(cl, 4096) : 0;
  bluetti_log_zip(z, cl, n);
  free(cl);
  httpd_resp_send_chunk(req, nullptr, 0);
  return ESP_OK;
}

// /connlog — the latest BLE connection attempt, as plain text (SD-free, browser-downloadable)
static esp_err_t h_connlog(httpd_req_t *req) {
  EXT_RAM_BSS_ATTR static char buf[4096];
  int n = bluetti_ble_conn_log(buf, sizeof buf);
  httpd_resp_set_type(req, "text/plain; charset=utf-8");
  if (n <= 0)
    httpd_resp_sendstr(req, "(no connection attempt logged yet)\n"
                            "Try connecting the Tab5 to the unit, then reload this page.\n");
  else
    httpd_resp_send(req, buf, n);
  return ESP_OK;
}

// /obd — the OBD-II adapter (Prius investigation): state and the recent raw lines.
// ?probe=1 runs one probe sweep (only while the car is READY).
static esp_err_t h_obd(httpd_req_t *req) {
  if (!bluetti_obd_enabled()) {  // hidden mode off: as if there were no such page
    httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "Not found");
    return ESP_OK;
  }
  char a[8] = {0};
  std::string note;
  char lg[4] = {0};
  bool logmode = qarg(req, "log", lg, sizeof(lg)) && lg[0] == '1';  // log page: no auto refresh
  if (qarg(req, "probe", a, sizeof(a)) && a[0] == '1')
    note = bluetti_obd_probe_request() ? "調査を始めました（1分ほどかかります）。" : "READY のときだけ調査できます。";
  bluetti_obd_status_t st;
  bluetti_obd_status(&st);
  static const char *const S[] = {"探しています", "接続中", "接続済み", "休止中（駐車中）"};
  std::string h = PAGE_HEAD;
  h += "<h2>プリウス（OBD-II）</h2>";
  if (!note.empty()) h += "<p><b>" + note + "</b></p>";
  char b[200];
  snprintf(b, sizeof(b), "<p>アダプター：%s %s<br>電圧：%s<br>車：%s<br>調査：%d 回%s</p>",
           st.state >= 0 && st.state <= 3 ? S[st.state] : "?", st.name,
           st.volt100 > 0 ? (std::to_string(st.volt100 / 100) + "." + (st.volt100 % 100 < 10 ? "0" : "") +
                             std::to_string(st.volt100 % 100) + " V").c_str() : "-",
           st.ready ? "READY" : "停止中", st.sweeps, st.sweeping ? "（実行中）" : "");
  h += b;
  bluetti_prius_t p;
  bluetti_obd_prius(&p);
  if (p.valid) {
    if (!logmode) h += "<meta http-equiv='refresh' content='5'>";
    int sum = 0;
    for (int i = 0; i < p.nblocks; i++) sum += p.block_mv[i];
    char t[512];
    snprintf(t, sizeof(t),
             "<h3>ハイブリッド電池</h3><p>SOC：<b>%s</b>　ブロック差：<b>%.2f V</b>（最低 #%d %.2f V／最高 #%d %.2f V）"
             "　合計：%.0f V<br>電池温度：%s　補機バッテリー：%s　水温：%s</p>",
             p.soc10 >= 0 ? (std::to_string(p.soc10 / 10) + "." + std::to_string(p.soc10 % 10) + " %").c_str() : "-",
             (p.max_mv - p.min_mv) / 1000.0, p.min_i + 1, p.min_mv / 1000.0, p.max_i + 1, p.max_mv / 1000.0,
             sum / 1000.0,
             p.temp_valid ? (std::to_string(p.t10[1] / 10) + " / " + std::to_string(p.t10[2] / 10) + " / " +
                             std::to_string(p.t10[3] / 10) + " ℃（吸気 " + std::to_string(p.t10[0] / 10) + " ℃）").c_str()
                          : "-",
             p.aux_mv > 0 ? (std::to_string(p.aux_mv / 1000) + "." + std::to_string(p.aux_mv % 1000 / 100) + " V").c_str()
                          : "-",
             p.coolant > -100 ? (std::to_string(p.coolant) + " ℃").c_str() : "-");
    h += t;
    int lo = p.min_mv - 200, hi = p.max_mv + 60;
    if (hi - lo < 400) hi = lo + 400;
    h += "<table style='border-collapse:collapse'>";
    for (int i = 0; i < p.nblocks; i++) {
      int w = (p.block_mv[i] - lo) * 300 / (hi - lo);
      const char *col = i == p.min_i ? "#ff6b6b" : i == p.max_i ? "#3ef0a8" : "#2fe6d6";
      snprintf(t, sizeof(t),
               "<tr><td>%d</td><td><div style='background:%s;height:14px;width:%dpx'></div></td>"
               "<td>%.3f V</td><td>%s</td></tr>",
               i + 1, col, w, p.block_mv[i] / 1000.0,
               p.res_valid ? (std::to_string(p.res_mohm[i]) + " mΩ").c_str() : "");
      h += t;
    }
    h += "</table><p class=s>数秒ごとに読み直します（この画面は5秒ごとに更新）。"
         "10秒ごとの記録：<a href='/sd/file?name=PRIUS.CSV'>PRIUS.CSV</a>。"
         "Tab5 では DEVICE を長押しで同じ画面が出ます。</p>";
  } else {
    h += "<p>READY にすると、ハイブリッド電池の値がここに出ます。</p>";
  }
  if (!logmode) {
    h += "<p><a class=b href='/obd?log=1'>調査ログを見る</a>（ログの画面は自動で更新しません）</p>"
         "<p><a class=b href='/weather'>外気温（天気予報から）</a></p>"
         "<p><a href='/'>戻る</a></p></body></html>";
    return sendHtml(req, h);
  }
  h += "<h3>調査ログ</h3><p><a class=b href='/obd?log=1'>ログを更新</a> <a class=b href='/obd'>値の画面に戻る</a></p>"
       "<p><a class=b href='/obd?log=1&probe=1'>調査する（READY のとき）</a></p>"
       "<p class=s>読むだけの命令しか送りません。駐車中は電圧だけを見て、車を起こしません。"
       "記録は SD の OBDLOG.TXT にも残ります（<a href='/sd/file?name=OBDLOG.TXT'>ダウンロード</a>）。"
       "512KB になると、それまでの分を OBDLOG1.TXT（<a href='/sd/file?name=OBDLOG1.TXT'>ダウンロード</a>）に移して新しく始めます。</p>";
  EXT_RAM_BSS_ATTR static char logbuf[12001];
  int n = bluetti_obd_log(logbuf, sizeof(logbuf) - 1);
  logbuf[n] = 0;
  h += "<pre style='white-space:pre-wrap;font-size:12px'>";
  for (int i = 0; i < n; i++) {
    char c = logbuf[i];
    if (c == '<') h += "&lt;";
    else if (c == '&') h += "&amp;";
    else h += c;
  }
  h += "</pre><p><a href='/obd?log=1'>ログを更新</a> ・ <a href='/obd'>値の画面</a> ・ <a href='/'>戻る</a></p></body></html>";
  return sendHtml(req, h);
}

// /weather — the outside temperature from the weather forecast (Open-Meteo) at
// a "home" spot, shown in the status bar. For everyone (no sensor needed); in
// the hidden PRIUS mode it stands in for the car's sensor while the car is off.
// Set by a 7-digit postal code (no hyphen) or by tapping a map.
// ?zip=1000001  ?lat=35.68&lon=139.76  ?clear=1
static esp_err_t h_weather(httpd_req_t *req) {
  char a[24] = {0}, b[24] = {0};
  std::string note;
  bool wait = false;
  if (qarg(req, "clear", a, sizeof(a)) && a[0] == '1') {
    bluetti_weather_clear();
    note = "家の場所を消しました。";
  } else if (qarg(req, "zip", a, sizeof(a))) {
    std::string z;
    for (char *c = a; *c; c++)
      if (*c >= '0' && *c <= '9') z += *c;
    if (bluetti_weather_lookup(z.c_str())) wait = true;
    else note = "郵便番号は7けたの数字で入れてください（ハイフンなし）。";
  } else if (qarg(req, "lat", a, sizeof(a)) && qarg(req, "lon", b, sizeof(b))) {
    double la = atof(a), lo = atof(b);
    if (la > -90 && la < 90 && lo > -180 && lo < 180 && (la != 0 || lo != 0)) {
      bluetti_weather_set_home((int)(la * 100000 + (la >= 0 ? 0.5 : -0.5)), (int)(lo * 100000 + (lo >= 0 ? 0.5 : -0.5)));
      note = "地図の場所を家にしました。";
    }
  } else if (qarg(req, "wait", a, sizeof(a))) {
    wait = true;
  }
  char place[160];
  if (wait) {
    int st = bluetti_weather_lookup_state(place, sizeof(place));
    if (st == 1) {
      std::string h = PAGE_HEAD;
      h += "<meta http-equiv='refresh' content='2;url=/weather?wait=1'><h2>外気温</h2><p>郵便番号を調べています…</p></body></html>";
      return sendHtml(req, h);
    }
    note = st == 2 ? std::string("「") + place + "」を家にしました。" : "郵便番号が見つからないか、インターネットにつながりませんでした。";
  }
  int la = 0, lo = 0, t10 = 0, age = -1;
  char ss[33] = "";
  bool has = bluetti_weather_home(&la, &lo, ss, sizeof(ss));
  bool wx = bluetti_weather_temp(&t10, &age);
  std::string h = PAGE_HEAD;
  h += "<link rel='stylesheet' href='https://unpkg.com/leaflet@1.9.4/dist/leaflet.css'>"
       "<script src='https://unpkg.com/leaflet@1.9.4/dist/leaflet.js'></script>";
  h += "<h2>外気温（天気予報から）</h2>";
  if (!note.empty()) h += "<p><b>" + note + "</b></p>";
  char t[512];
  if (has) {
    const char *pl = bluetti_weather_place();
    snprintf(t, sizeof(t), "<p>登録：<b>%s</b><br>家の Wi-Fi：%s</p>", pl[0] ? pl : "地図の場所",
             ss[0] ? ss : "（どの Wi-Fi でも）");
    h += t;
    if (wx) {
      snprintf(t, sizeof(t), "<p>外気温：<b>%.1f ℃</b>（%d 分前）</p>", t10 / 10.0, age / 60);
      h += t;
    } else {
      h += "<p>外気温：まだ取れていません（家の Wi-Fi につながっているときに 15 分ごとに取ります）。</p>";
    }
  } else {
    h += "<p>家の場所を登録すると、その場所の気温を天気予報から取って、画面上のバーに表示します"
         "（日付の場所に「OUT 12C」のように出ます）。センサーは要りません。</p>";
  }
  h += "<h3>郵便番号で登録</h3><form action='/weather'><input name='zip' inputmode='numeric' maxlength='8' "
       "placeholder='1000001' style='font-size:20px;width:9em'> <button class=b>登録</button></form>"
       "<p class=s>ハイフンなしの7けた。家の Wi-Fi につながっている Tab5 で登録してください（そのときの Wi-Fi を「家」とします）。</p>"
       "<h3>地図で登録</h3><div id=m style='height:320px'></div>"
       "<p><a class=b id=go href='#' style='display:none'>この場所を家にする</a></p>";
  snprintf(t, sizeof(t),
           "<script>var c=[%s,%s],z=%d,m=L.map('m').setView(c,z),k=null;"
           "L.tileLayer('https://tile.openstreetmap.org/{z}/{x}/{y}.png',{maxZoom:18,"
           "attribution:'&copy; OpenStreetMap'}).addTo(m);%s"
           "m.on('click',function(e){var p=e.latlng;if(k)k.setLatLng(p);else k=L.marker(p).addTo(m);"
           "var g=document.getElementById('go');g.style.display='inline-block';"
           "g.href='/weather?lat='+p.lat.toFixed(5)+'&lon='+p.lng.toFixed(5);});</script>",
           has ? std::to_string(la / 100000.0).c_str() : "36.2", has ? std::to_string(lo / 100000.0).c_str() : "138.2",
           has ? 13 : 5, has ? "k=L.marker(c).addTo(m);" : "");
  h += t;
  h += "<p class=s>場所は Tab5 の中だけに保存します。天気を聞くときに Open-Meteo へ、郵便番号を調べるときに "
       "HeartRails Geo API へ送ります。地図は OpenStreetMap です。</p>";
  if (has) h += "<p><a class=b href='/weather?clear=1'>家の場所を消す（表示をやめる）</a></p>";
  h += bluetti_obd_enabled() ? "<p><a href='/obd'>プリウスの画面</a> ・ <a href='/'>戻る</a></p></body></html>"
                             : "<p><a href='/'>戻る</a></p></body></html>";
  return sendHtml(req, h);
}

// /speed: the three legs of the shared net, measured by the device that opens it
static esp_err_t h_speed(httpd_req_t *req) {
  std::string h = PAGE_HEAD;
  h += "<h2>速度テスト</h2><p>この機器を Tab5 の「ネットの中継」につないで測ります。約 30 秒かかり、20〜50 MB ほど通信します。</p>"
       "<button class=b id=go onclick=run()>はじめる</button><p>1. インターネット → Tab5：<b id=a>-</b></p><p>2. Tab5 → この機器：<b id=b>-</b></p>"
       "<p>3. インターネット → この機器：<b id=c>-</b></p><p id=w></p><hr><h3>原因を調べる</h3><p>2 と 3 の速さを、Bluetooth の見張りあり・なしで交互に 4 回ずつ測ります（約 2 分、30〜80 MB ほど）。測っている間は StickS3 のリモコンがときどき効きません。</p><button class=b id=ab onclick=cmp()>くらべる</button><p>2. Tab5 → この機器</p><p>見張りあり：<b id=d0>-</b></p><p>見張りなし：<b id=d1>-</b></p><p>3. インターネット → この機器</p><p>見張りあり：<b id=e0>-</b></p><p>見張りなし：<b id=e1>-</b></p>";
  const int wd = bluetti_wifi_width();
  h += "<hr><h3>無線チップ（C6）を調べる</h3><p>どこで詰まっているかを数字で出します（約 1 分、30〜60 MB）。</p><button class=b id=cb onclick=det()>くわしく測る</button><pre id=co style='white-space:pre-wrap'></pre>"
       "<p>Tab5 が配る電波：いま <b>";
  h += wd == 1 ? "Wi-Fi 4・40 MHz" : wd == 2 ? "Wi-Fi 4・20 MHz（前の設定）" : "Wi-Fi 6・20 MHz（新しい設定）";
  h += "</b></p><p id=sw>";
  if (wd != 0) h += "<button class=b onclick=bw('ax')>Wi-Fi 6 にする</button> ";
  if (wd != 2) h += "<button class=b onclick=bw('20')>Wi-Fi 4 にして比べる</button> ";
  if (wd != 1) h += "<button class=b onclick=bw('40')>電波の幅を 40 MHz にして比べる</button>";
  h += "</p>";
  h += "<h3>空いているチャンネル</h3><p>まわりの Wi-Fi を調べて、1・6・11 のうち一番空いているものに変えます。つないでいる機器は数秒切れます。</p><button class=b id=chb onclick=chf()>探して変える</button><p id=cho></p>";
  h += "<h3>ドングルを静かにして比べる</h3><p>ドングルを挿し、スマホの Wi-Fi につながってから押してください（約 2 分半、60〜100 MB）。</p><button class=b id=sb onclick=sweep()>順に測る</button><pre id=so style='white-space:pre-wrap'></pre>";
  h += "<script>"
       "const $=i=>document.getElementById(i),mb=x=>(x/1000).toFixed(1)+' Mbps',nap=t=>new Promise(r=>setTimeout(r,t));"
       "async function dl(u,n,ms){const ac=new AbortController();let got=0,base=0,t0=0;const s=performance.now();const stop=setTimeout(()=>ac.abort(),ms);"
       "const one=async()=>{try{while(performance.now()-s<ms){const r=await fetch(u+(u.includes('?')?'&':'?')+'x='+Math.random(),{signal:ac.signal,cache:'no-store'});if(!r.ok)return;const d=r.body.getReader();"
       "for(;;){const v=await d.read();if(v.done)break;got+=v.value.length;const t=performance.now();if(!t0&&t-s>1500){t0=t;base=got}}}}catch(e){}};"
       "await Promise.all(Array.from({length:n},one));clearTimeout(stop);const e=performance.now();return t0&&e>t0?(got-base)*8/(e-t0):0}"
       "async function who(o){let w='';try{w=await(await fetch('/speed/c6?do=who',{headers:{'X-DP':'1'}})).text()}catch(e){}if(w=='own'||w=='?')return true;"
       "o.textContent=(w=='phone'?'この機器は、ネットを出している iPhone 側にいます。':'この機器は、別の Wi-Fi（自宅など）につながっています。')+'Tab5 の「ネットの中継」の Wi-Fi につなぎ、このページを開き直してから測ってください。';return false}"
       "async function run(){if(!await who($('w')))return;$('go').disabled=true;for(const i of 'abc')$(i).textContent='-';let a=0;$('a').textContent='測定中…';try{await fetch('/speed/net?start=1');"
       "for(let i=0;i<40;i++){await nap(1000);const j=await(await fetch('/speed/net')).json();a=j.kbps;if(j.state!=1){$('w').textContent=j.way;break}}}catch(e){}$('a').textContent=a?mb(a):'測れませんでした';"
       "$('b').textContent='測定中…';const b=await dl('/speed/data',1,8000);$('b').textContent=b?mb(b):'測れませんでした';await nap(1500);"
       "$('c').textContent='測定中…';const c=await dl('https://raw.githubusercontent.com/xcygnus764/Bluetti-Tab5/main/ota/beta/bluetti-tab5.bin',3,10000);$('c').textContent=c?mb(c):'測れませんでした';"
       "try{await fetch('/speed/net?b='+Math.round(b)+'&c='+Math.round(c))}catch(e){}$('go').disabled=false}"
       "const BIN='https://raw.githubusercontent.com/xcygnus764/Bluetti-Tab5/main/ota/beta/bluetti-tab5.bin',av=x=>Math.round(x.reduce((p,c)=>p+c,0)/x.length);"
       "async function cmp(){$('ab').disabled=$('go').disabled=true;const r={d0:[],d1:[],e0:[],e1:[]};for(const k in r)$(k).textContent='測定中…';"
       "const put=(k,v)=>{r[k].push(v);$(k).textContent=r[k].map(x=>(x/1000).toFixed(1)).join(' / ')+'　平均 '+mb(av(r[k]))};"
       "for(let i=0;i<8;i++){const q=(i%4==1||i%4==2)?1:0;try{await fetch('/speed/net?hold='+(q?1:2))}catch(e){}await nap(1200);put('d'+q,await dl('/speed/data',1,5000));await nap(500);put('e'+q,await dl(BIN,3,7000));await nap(500)}"
       "try{await fetch('/speed/net?hold=0&on='+av(r.d0)+'&off='+av(r.d1)+'&ion='+av(r.e0)+'&ioff='+av(r.e1))}catch(e){}$('ab').disabled=$('go').disabled=false}"
       "const c6=async u=>{try{return await(await fetch('/speed/c6?do='+u,{headers:{'X-DP':'1'}})).text()}catch(e){return ''}};"
       "async function chf(){const b=$('chb'),o=$('cho');b.disabled=true;o.textContent='調べています…';let t=await c6('chfind');if(t=='ok'){for(let i=0;i<15;i++){await nap(2000);t=await c6('chsay');if(t&&t!='busy')break}}o.textContent=(t&&t!='busy')?t:'つながるまで待って、もう一度押してください';b.disabled=false}"
       "async function det(){if(!await who($('co')))return;const B=['cb','go','ab','sw'];B.forEach(i=>$(i).disabled=true);const o=$('co');o.textContent='';const add=t=>o.textContent+=t+'\\n';const s=await c6('start');"
       "if(s!='ok'){add(s=='old'?'C6 のプログラムが古いので測れません（C6 RADIO で 2.13.84 を書き込んでください）':'C6 から答えがありません');B.forEach(i=>$(i).disabled=false);return}"
       "add('測定中（約 1 分）…');let r='';const one=async(t,w,f)=>{await c6('start');const k=Math.round(await f());r+='■ '+t+'　'+mb(k)+'\\n'+await c6('tell&what='+w+'&k='+k)+'\\n\\n';o.textContent=r;await nap(1500)};"
       "await one('Tab5 → この機器',1,()=>dl('/speed/data',1,7000));await one('インターネット → この機器',2,()=>dl(BIN,3,9000));"
       "await one('インターネット → Tab5（Tab5 自身の受信。中継の速さとは別）',3,async()=>{let a=0;try{await fetch('/speed/net?start=1');for(let i=0;i<40;i++){await nap(1000);const j=await(await fetch('/speed/net')).json();a=j.kbps;if(j.state!=1)break}}catch(e){}return a});"
       "add('おわり');B.forEach(i=>$(i).disabled=false)}"
       "async function sweep(){if(!await who($('so')))return;const B=['cb','go','ab','sw','sb'];B.forEach(i=>$(i).disabled=true);const o=$('so');"
       "if(await c6('start')!='ok'){o.textContent='C6 から答えがありません';B.forEach(i=>$(i).disabled=false);return}let r='',S=[];"
       "const one=async(t,m,w,wait)=>{o.textContent=r+t+' 準備中…';await c6('calm'+m);await nap(wait);const st=await c6('calm');r+=t+'（'+st+'）\\n';o.textContent=r+'測定中…';"
       "await c6('start');const k=Math.round(await dl('/speed/data',1,7000));r+='　Tab5 → この機器　'+mb(k)+'　'+await c6('tell&what='+w+'&k='+k)+'\\n';o.textContent=r+'測定中…';await nap(1000);"
       "await c6('start');const g=Math.round(await dl(BIN,3,10000));r+='　ネット → この機器　'+mb(g)+'　'+await c6('tell&what='+(w+1)+'&k='+g)+'\\n'};"
       "await one('① ふだん',0,12,1500);await one('② BT テザリングを待機',1,14,9000);await one('③ BT テザリングを切る',2,16,5000);await one('④ ③＋BLUETTI もゆっくり',3,18,5000);await one('⑤ ふだん（2 回目）',0,20,15000);"
       "o.textContent=r+'おわり';B.forEach(i=>$(i).disabled=false)}"
       "async function bw(n){if(!confirm('Tab5 を再起動して、電波の設定を切り替えますか？'))return;const o=$('co');if(await c6('bw'+n)!='ok'){o.textContent='切り替えできませんでした';return}o.textContent='再起動しています（約 1 分）。Tab5 の Wi-Fi につながると、このページは自動で開き直します';o.scrollIntoView();await nap(20000);for(;;){await nap(3000);const ac=new AbortController(),t=setTimeout(()=>ac.abort(),4000);try{const r=await fetch('/speed/c6?do=who',{headers:{'X-DP':'1'},signal:ac.signal,cache:'no-store'});if(r.ok&&await r.text()=='own'){location.reload();return}}catch(e){}clearTimeout(t)}}</script><p><a href='/'>戻る</a></p></body></html>";
  return sendHtml(req, h);
}
extern "C" int bluetti_antenna(int how);  // main.cpp
extern "C" void bluetti_light_test(bool off);
static volatile int64_t s_sweepAt = 0;
void bluetti_web_tick(void) {  // about once a second: the page was closed in the middle of the sweep
  if (!s_sweepAt || esp_timer_get_time() - s_sweepAt < 40000000LL) return;
  s_sweepAt = 0;
  bluetti_light_test(false);
  esp_wifi_set_max_tx_power(80);
}
// The C6 in numbers: ?do=start | tell&what=1..4&k=<kbps the device measured> | rest (dongle) | ant0 | ant2 (antenna switch held / as before) | bw40 | bw20 | bwax (restarts).
// Only from our own page: the extra header keeps other sites out.
static const char *speed_who(httpd_req_t *req) {  // which way does this device come in?
  sockaddr_storage a = {};
  socklen_t n = sizeof(a);
  if (getpeername(httpd_req_to_sockfd(req), (sockaddr *)&a, &n) != 0) return "?";
  uint32_t ip = 0;
  if (a.ss_family == AF_INET) ip = ntohl(((sockaddr_in *)&a)->sin_addr.s_addr);
#if CONFIG_LWIP_IPV6
  else if (a.ss_family == AF_INET6) { const uint8_t *b = ((sockaddr_in6 *)&a)->sin6_addr.s6_addr; ip = (uint32_t)b[12] << 24 | b[13] << 16 | b[14] << 8 | b[15]; }
#endif
  if (ip >> 8 == ntohl(esp_ip4addr_aton(bluetti_share_ip())) >> 8) return "own";
  return ip >> 8 == 0xAC140A ? "phone" : "other";  // 172.20.10.x: the iPhone that gives the net
}
static esp_err_t h_speedc6(httpd_req_t *req) {
  char q[64] = "", d[8] = "", v[12], x[4] = "";
  httpd_req_get_url_query_str(req, q, sizeof(q));
  httpd_query_key_value(q, "do", d, sizeof(d));
  httpd_resp_set_type(req, "text/plain; charset=utf-8");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  if (httpd_req_get_hdr_value_str(req, "X-DP", x, sizeof(x)) != ESP_OK) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "header");
  if (!strcmp(d, "who")) return httpd_resp_sendstr(req, speed_who(req));
  if (!strcmp(d, "start")) return httpd_resp_sendstr(req, bluetti_c6_stat_start() ? "ok" : bluetti_c6_stat_ok() ? "busy" : "old");
  if (!strcmp(d, "rest") || !strcmp(d, "back")) {
    bluetti_dongle_quiet(d[0] == 'r' ? 20 : 0);
    return httpd_resp_sendstr(req, "ok");
  }
  if (!strcmp(d, "chfind") || !strcmp(d, "chsay")) {
    char t[160];
    if (d[2] == 'f') {
      const int r = bluetti_share_ch_find();
      return httpd_resp_sendstr(req, r == 0 ? "ok" : r == 1 ? "いまは Wi-Fi につながっているので、その Wi-Fi と同じチャンネルになります" : r == 3 ? "ネットの中継がオフです" : "いまは調べられません。少し待ってください");
    }
    int l[3];
    if (bluetti_share_ch_busy()) return httpd_resp_sendstr(req, "busy");
    if (!bluetti_share_ch_loads(l)) snprintf(t, sizeof(t), "いま %d", bluetti_share_channel());
    else snprintf(t, sizeof(t), "いま %d（混み具合  1：%d  6：%d  11：%d、小さいほど空き）", bluetti_share_channel(), l[0], l[1], l[2]);
    return httpd_resp_sendstr(req, t);
  }
  if (!strncmp(d, "calm", 4)) {  // calm0..3, or calm = what is it now
    if (d[4] >= '0' && d[4] <= '3') bluetti_dongle_calm(d[4] - '0', 60);
    char t[80];
    bluetti_dongle_calm_text(t, sizeof(t));
    if (!d[4]) { char m[110]; snprintf(m, sizeof(m), "c6 test: dongle now: %s", t); ui_event(-1, m, ""); }
    return httpd_resp_sendstr(req, t);
  }
  if (!strcmp(d, "ant0") || !strcmp(d, "ant2")) {
    char t[32];
    const int was = bluetti_antenna(d[3] - '0');
    vTaskDelay(pdMS_TO_TICKS(50));
    const int now = bluetti_antenna(d[3] - '0');
    snprintf(t, sizeof(t), "%d %d", was, now);
    if (d[3] == '2') {  // never left like that
      static esp_timer_handle_t tm = nullptr;
      esp_timer_create_args_t a = {};
      a.callback = [](void *) { bluetti_antenna(0); };
      a.name = "ant";
      if (!tm) esp_timer_create(&a, &tm);
      if (tm) { esp_timer_stop(tm); esp_timer_start_once(tm, 25000000); }
      char m[64];
      snprintf(m, sizeof(m), "antenna: not held for the test (the line is %s)", now & 1 ? "high" : "low");
      ui_event(-1, m, "");
    }
    return httpd_resp_sendstr(req, t);
  }
  if (!strcmp(d, "pw") || !strcmp(d, "dark")) s_sweepAt = esp_timer_get_time();
  // the sweep: pw=<quarter dBm>, light=0/1, Bluetooth of the C6 off, restart at the end
  if (!strcmp(d, "pw")) {
    const int p = httpd_query_key_value(q, "v", v, sizeof(v)) == ESP_OK ? atoi(v) : 80;
    const esp_err_t e = esp_wifi_set_max_tx_power((int8_t)(p < 8 ? 8 : p > 80 ? 80 : p));
    int8_t now = 0;
    wifi_ps_type_t ps = WIFI_PS_NONE;
    esp_wifi_get_max_tx_power(&now);
    esp_wifi_get_ps(&ps);
    char m[80];
    snprintf(m, sizeof(m), "c6 test: send power %d.%02d dBm (%s), power save %d", now / 4, now % 4 * 25, esp_err_to_name(e), (int)ps);
    ui_event(-1, m, "");
    return httpd_resp_sendstr(req, e == ESP_OK ? "ok" : "no");
  }
  if (!strcmp(d, "dark") || !strcmp(d, "lit")) {
    bluetti_light_test(d[0] == 'd');
    return httpd_resp_sendstr(req, "ok");
  }
  if (!strcmp(d, "btoff")) return httpd_resp_sendstr(req, bluetti_c6_bt_off() ? "ok" : "no");
  if (!strcmp(d, "reboot")) {
    httpd_resp_sendstr(req, "ok");
    vTaskDelay(pdMS_TO_TICKS(800));
    bluetti_dongle_bye();
    esp_restart();
  }
  if (!strcmp(d, "bw40") || !strcmp(d, "bw20") || !strcmp(d, "bwax")) {
    bluetti_wifi_width_set(d[2] == '4' ? 1 : d[2] == '2' ? 2 : 0);
    httpd_resp_sendstr(req, "ok");
    vTaskDelay(pdMS_TO_TICKS(800));
    bluetti_dongle_bye();
    esp_restart();
  }
  c6stat_t s;
  if (strcmp(d, "tell") || !bluetti_c6_stat_get(&s)) return httpd_resp_sendstr(req, "C6 から答えがありません");
  const int what = httpd_query_key_value(q, "what", v, sizeof(v)) == ESP_OK ? atoi(v) : 0;
  const int k = httpd_query_key_value(q, "k", v, sizeof(v)) == ESP_OK ? atoi(v) : 0;
  const unsigned n = s.ap_pk + s.sta_pk, agg10 = s.ba ? s.ba_bits * 10 / s.ba : 0, rty = s.mpdu ? s.retry * 100 / s.mpdu : 0;
  const unsigned air = s.ms ? (unsigned)((uint64_t)s.rtt_ms * 100 / s.ms) : 0, wt = s.ms ? s.wait_ms * 100 / s.ms : 0;
  char as[12] = "-";
  if (air <= 100) snprintf(as, sizeof(as), "%u%%", air);  // the driver's sum is wrong right after a start
  static const char *const W[] = {"?", "Tab5 -> device", "internet -> device", "internet -> Tab5", "Tab5 -> device, antenna not held", "as usual", "15 dBm", "10 dBm", "5 dBm", "backlight off", "as usual again", "C6 Bluetooth off", "dongle usual", "dongle usual, whole way", "phone link resting", "phone link resting, whole way", "phone link cut", "phone link cut, whole way", "cut and slow BLE", "cut and slow BLE, whole way", "dongle usual again", "dongle usual again, whole way"};
  char m[230];
  snprintf(m, sizeof(m), "c6 test: %s %d.%d Mbps, core busy %u%% (wifi %u recv %u send %u sdio %u other %u), waits %u%% %u pk, given up %u", W[what >= 1 && what <= 21 ? what : 0], k / 1000, k / 100 % 10,
           (unsigned)(s.idle > 1000 ? 0 : (1000 - s.idle) / 10), (unsigned)s.wifi / 10, (unsigned)s.recv / 10, (unsigned)s.send / 10, (unsigned)s.sdio / 10, (unsigned)s.other / 10, wt, (unsigned)s.waited, (unsigned)s.dropped);
  ui_event(-1, m, "");
  snprintf(m, sizeof(m), "c6 test: pk %u ap %u sta %u up; air %u%%, %u bursts, %u.%u pk each, again %u%%, no cts %u no ack %u; ap %d dBm %uMHz phy %u, sta %d dBm %uMHz phy %u", (unsigned)s.ap_pk, (unsigned)s.sta_pk, (unsigned)s.up_pk, air,
           (unsigned)s.ppdu, agg10 / 10, agg10 % 10, rty, (unsigned)s.fail_cts, (unsigned)s.fail_ack, (int)s.ap_rssi, (unsigned)s.ap_bw, (unsigned)s.ap_phy, (int)s.sta_rssi, (unsigned)s.sta_bw, (unsigned)s.sta_phy);
  ui_event(-1, m, "");
  snprintf(m, sizeof(m), "c6 test: %u send buffers (%s), %u receive, window %u, C6 RAM free %uK lowest %uK, bus %d MHz, %u ms", (unsigned)s.tx_num, s.tx_type ? "as needed" : "fixed", (unsigned)s.rx_num, (unsigned)s.ba_win,
           (unsigned)s.free_b / 1024, (unsigned)s.min_b / 1024, (bluetti_c6_bus_real() + 500) / 1000, (unsigned)s.ms);
  ui_event(-1, m, "");
  if (what >= 5) {  // the sweep: one line each
    const unsigned us = s.ppdu && air <= 100 ? (unsigned)((uint64_t)s.rtt_ms * 1000 / s.ppdu) : 0;
    char o[160];
    snprintf(o, sizeof(o), "送り直し %u%%、まとめ %u.%u 個、1 回 %u.%u ms、%d dBm", rty, agg10 / 10, agg10 % 10, us / 1000, us / 100 % 10, (int)s.ap_rssi);
    return httpd_resp_sendstr(req, o);
  }
  char o[800];
  snprintf(o, sizeof(o),
           "C6 の忙しさ %u%%（Wi-Fi %u、送り %u、受け %u、線 %u、ほか %u）\n"
           "送信バッファの空き待ち %u%%（%u 回、あきらめ %u）\n"
           "電波で送っていた時間 %s、1 回にまとめた数 %u.%u 個、送り直し %u%%\n"
           "送信バッファ %u 個、C6 のメモリ残り %u KB（最低 %u KB）、C6 との線（BUS）%d MHz、電波 %d / %d dBm、電波の幅 %u MHz、つながっている機器：%s、%u パケット",
           (unsigned)(s.idle > 1000 ? 0 : (1000 - s.idle) / 10), (unsigned)s.wifi / 10, (unsigned)s.recv / 10, (unsigned)s.send / 10, (unsigned)s.sdio / 10, (unsigned)s.other / 10, wt, (unsigned)s.waited, (unsigned)s.dropped, as,
           agg10 / 10, agg10 % 10, rty, (unsigned)s.tx_num, (unsigned)s.free_b / 1024, (unsigned)s.min_b / 1024, (bluetti_c6_bus_real() + 500) / 1000, (int)s.ap_rssi, (int)s.sta_rssi, (unsigned)s.ap_bw, !s.ap_phy ? "なし" : s.ap_phy & 8 ? "Wi-Fi 6" : "Wi-Fi 4", n);
  return httpd_resp_sendstr(req, o);
}
static esp_err_t h_speednet(httpd_req_t *req) {
  char q[96] = "", v[12];
  httpd_req_get_url_query_str(req, q, sizeof(q));
  if (httpd_query_key_value(q, "start", v, sizeof(v)) == ESP_OK) bluetti_speed_start();
  if (httpd_query_key_value(q, "b", v, sizeof(v)) == ESP_OK) {  // the device's own two figures, for the log
    const int b = atoi(v), c = httpd_query_key_value(q, "c", v, sizeof(v)) == ESP_OK ? atoi(v) : 0;
    char m[140];
    snprintf(m, sizeof(m), "speed: Tab5 to a device %d.%d Mbps, internet to it %d.%d Mbps (waits so far: in %u out %u)", b / 1000, b / 100 % 10, c / 1000, c / 100 % 10, bluetti_speed_waits(true), bluetti_speed_waits(false));
    ui_event(-1, m, "");
  }
  if (httpd_query_key_value(q, "hold", v, sizeof(v)) == ESP_OK) bluetti_ble_scan_hold(atoi(v) == 1 ? 25 : atoi(v) == 2 ? -25 : 0);
  if (httpd_query_key_value(q, "off", v, sizeof(v)) == ESP_OK) {
    auto num = [&](const char *k) { return httpd_query_key_value(q, k, v, sizeof(v)) == ESP_OK ? atoi(v) : 0; };
    const int off = num("off"), on = num("on"), ion = num("ion"), ioff = num("ioff");
    char m[200];
    snprintf(m, sizeof(m), "speed: Tab5 to a device %d.%d Mbps with the Bluetooth scan, %d.%d without; internet to it %d.%d with, %d.%d without (waits so far: in %u out %u)", on / 1000, on / 100 % 10, off / 1000, off / 100 % 10, ion / 1000, ion / 100 % 10, ioff / 1000, ioff / 100 % 10, bluetti_speed_waits(true), bluetti_speed_waits(false));
    ui_event(-1, m, "");
  }
  speed_info_t s;
  bluetti_speed_info(&s);
  char j[260];
  snprintf(j, sizeof(j), "{\"state\":%d,\"kbps\":%d,\"peak\":%d,\"left\":%d,\"way\":\"%s, C6 %s, bus %d MHz\"}", s.state, s.kbps, s.peak, s.left, s.way, bluetti_c6_version(), (bluetti_c6_bus_real() + 500) / 1000);
  httpd_resp_set_type(req, "application/json");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  return httpd_resp_send(req, j, HTTPD_RESP_USE_STRLEN);
}
static esp_err_t h_speeddata(httpd_req_t *req) {  // as fast as it goes, 9 s at most
  const int N = 16384;
  char *buf = (char *)heap_caps_malloc(N, MALLOC_CAP_SPIRAM);
  if (!buf) return ESP_FAIL;
  for (int i = 0; i < N; i++) buf[i] = (char)(i * 31 + (i >> 5));
  bluetti_power_job(true);
  httpd_resp_set_type(req, "application/octet-stream");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  const int64_t t0 = esp_timer_get_time();
  esp_err_t e = ESP_OK;
  while (e == ESP_OK && esp_timer_get_time() - t0 < 9000000) e = httpd_resp_send_chunk(req, buf, N);
  if (e == ESP_OK) httpd_resp_send_chunk(req, nullptr, 0);
  bluetti_power_job(false);
  heap_caps_free(buf);
  return e;
}

// /voice: the owner's recording for Siri. The browser turns any sound file into 48 kHz mono
// and trims it; it is kept on the SD card only.
static esp_err_t h_voicepage(httpd_req_t *req) {
  char q[64] = "", d[8] = "", v[12];
  httpd_req_get_url_query_str(req, q, sizeof(q));
  if (httpd_query_key_value(q, "do", d, sizeof(d)) == ESP_OK) {
    char x[4] = "";
    if (httpd_req_get_hdr_value_str(req, "X-DP", x, sizeof(x)) != ESP_OK) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "header");
    auto num = [&](const char *k, int o) { return httpd_query_key_value(q, k, v, sizeof(v)) == ESP_OK ? atoi(v) : o; };
    httpd_resp_set_type(req, "text/plain");
    if (!strcmp(d, "play")) return httpd_resp_sendstr(req, bluetti_voice_play("web page") ? "ok" : "no");
    if (!strcmp(d, "del")) { bluetti_voice_delete(); return httpd_resp_sendstr(req, "ok"); }
    if (!strcmp(d, "set")) {
      int a, b;
      bluetti_voice_hours(&a, &b);
      bluetti_voice_set_hours(num("a", a), num("b", b));
      bluetti_voice_set_vol(num("vol", bluetti_voice_vol()));
      const int w = num("w", bluetti_voice_which());
      if (w != bluetti_voice_which() && bluetti_voice_has(w)) bluetti_voice_set_which(w);
      const int on = num("auto", bluetti_voice_auto());
      if ((on == 1) != bluetti_voice_auto()) bluetti_voice_set_auto(on == 1 && bluetti_voice_have());
      return httpd_resp_sendstr(req, "ok");
    }
    return httpd_resp_sendstr(req, "no");
  }
  int a, b;
  bluetti_voice_hours(&a, &b);
  const bool have = bluetti_voice_have(), own = bluetti_voice_has(0), mac = bluetti_voice_has(1);
  const int which = bluetti_voice_which();
  std::string h = PAGE_HEAD;
  h += "<h2>Siri に声で頼む</h2><p>録音した「Hey Siri、インターネット共有をオンにして」を Tab5 のスピーカーから流し、眠っている iPhone のテザリングを起こします（試験）。</p>";
  h += std::string("<p>自分の声：<b>") + (own ? "あり" : "なし") + "</b>　機械の声：<b>" + (mac ? "あり" : "なし") + "</b>　使う声：<b>" + (!have ? "-" : which ? "機械の声" : "自分の声") + "</b></p>";
  h += "<h3>1. 声を入れる</h3><p><b>自分の声</b>（おすすめ。「Hey Siri」は本人の声に反応します）<br>ボイスメモなどで録音し、「ファイル」に保存してから選んでください（10 秒まで）。</p>"
       "<p><input type=file id=f accept='audio/*,video/*,.m4a'></p><button class=b onclick=up()>Tab5 に入れる</button>"
       "<p><b>機械の声</b>（iPhone の「Hey Siri」は反応しないことが多いです。ドングルがあれば、本体の「Bluetooth で Siri を呼ぶ」がおすすめ。声を入れなくても使えます）<br><select id=mv><option value=1>女性の声<option value=2>女性の声・ゆっくり<option value=3>低い声</select></p>"
       "<button class=b onclick=mac()>この声を入れる</button>";
  if (have) {
    h += "<h3>2. 試す</h3><button class=b onclick=\"go('play','流しました。90 秒のあいだ iPhone の Wi-Fi を探します')\">いま流す</button>"
         "<h3>3. 設定</h3><p>使う声 <select id=wh><option value=0>自分の声<option value=1" + std::string(which ? " selected" : "") + ">機械の声</select></p><p>自動で流す（iPhone の Wi-Fi が見つからないとき、最大 3 回）<br><select id=au><option value=0>しない<option value=1";
    h += std::string(bluetti_voice_auto() ? " selected" : "") + ">する</select></p><p>自動で流さない時間 <input id=qa type=number min=0 max=23 style='width:4em' value=" + std::to_string(a) +
         "> 時から <input id=qb type=number min=0 max=23 style='width:4em' value=" + std::to_string(b) + "> 時まで</p><p>音量 <input id=vo type=number min=30 max=100 style='width:4em' value=" +
         std::to_string(bluetti_voice_vol()) + "> （30〜100）</p><button class=b onclick=st()>保存</button> <button class=b onclick=\"if(confirm('自分の声の録音を消しますか？'))go('del','消しました').then(()=>location.reload())\">自分の声を消す</button>";
  }
  h += "<p id=m style='white-space:pre-wrap'></p><p class=s>機械の声：HTS Voice \"Mei\"（名古屋工業大学、<a href=https://creativecommons.org/licenses/by/3.0/>CC BY 3.0</a>）を Open JTalk で合成。録音はこの Tab5 の SD カードだけに置きます。ログや設定のバックアップには入りません。</p>"
       "<script>const $=i=>document.getElementById(i),say=t=>$('m').textContent=t;"
       "const get=async u=>{const r=await fetch('/voice?do='+u,{headers:{'X-DP':'1'},cache:'no-store'});return await r.text()=='ok'};"
       "async function go(d,t){let ok=false;try{ok=await get(d)}catch(e){}say(ok?t:'できませんでした')}"
       "function st(){return go('set&a='+$('qa').value+'&b='+$('qb').value+'&vol='+$('vo').value+'&auto='+$('au').value+'&w='+$('wh').value,'保存しました').then(()=>setTimeout(()=>location.reload(),1000))}"
       "function pcm(x){let p=0;for(const v of x)p=Math.max(p,Math.abs(v));if(p<0.005)return null;let a=0,b=x.length-1;const t=p*0.04;while(a<b&&Math.abs(x[a])<t)a++;while(b>a&&Math.abs(x[b])<t)b--;"
       "a=Math.max(0,a-7200);b=Math.min(x.length,b+7200);const o=new Int16Array(b-a),g=0.95/p;for(let i=a;i<b;i++)o[i-a]=Math.max(-32767,Math.min(32767,Math.round(x[i]*g*32767)));return o}"
       "async function up(){const f=$('f').files[0];if(!f){say('先に録音のファイルを選んでください');return}await put(0,()=>f.arrayBuffer())}"
       "function mac(){return put(1,async()=>{const r=await fetch('https://raw.githubusercontent.com/xcygnus764/Bluetti-Tab5/main/ota/voice/siri'+$('mv').value+'.m4a');if(!r.ok)throw 0;return r.arrayBuffer()})}"
       "async function put(k,src){say('変換しています…');let d,o;try{d=await src()}catch(e){say(k?'声を取りに行けませんでした。インターネットにつながっているか確かめてください':'このファイルは読めませんでした');return}try{const A=window.AudioContext||window.webkitAudioContext,O=window.OfflineAudioContext||window.webkitOfflineAudioContext;"
       "const c=new A(),s=await c.decodeAudioData(d);c.close();if(s.duration>30){say('長すぎます。10 秒までにしてください');return}const r=new O(1,Math.ceil(s.duration*48000),48000),n=r.createBufferSource();n.buffer=s;n.connect(r.destination);n.start();"
       "o=pcm((await r.startRendering()).getChannelData(0))}catch(e){say('このファイルは読めませんでした');return}if(!o){say('音が入っていないようです');return}if(o.length>480000){say('長すぎます。10 秒までにしてください');return}if(o.length<24000){say('短すぎます');return}"
       "say('送っています…');let ok=false;try{const r=await fetch('/voice?s='+k,{method:'POST',headers:{'X-DP':'1','Content-Type':'application/octet-stream'},body:o.buffer});ok=await r.text()=='ok'}catch(e){}"
       "if(ok){say('入りました');setTimeout(()=>location.reload(),1200)}else say('入れられませんでした。SD カードが入っているか確かめてください')}</script><p><a href='/'>戻る</a></p></body></html>";
  return sendHtml(req, h);
}
static esp_err_t h_voicepost(httpd_req_t *req) {
  char x[4] = "";
  if (httpd_req_get_hdr_value_str(req, "X-DP", x, sizeof(x)) != ESP_OK) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "header");
  const int n = (int)req->content_len;
  if (n < 9600 || n > 960000 || n % 2) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "size");
  char *b = (char *)heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!b) return httpd_resp_send_500(req);
  int got = 0, slow = 0;
  while (got < n) {
    const int k = httpd_req_recv(req, b + got, n - got < 16384 ? n - got : 16384);
    if (k > 0) { got += k; slow = 0; continue; }
    if (k == HTTPD_SOCK_ERR_TIMEOUT && ++slow < 4) continue;
    break;
  }
  char q[16] = "", s[4] = "0";
  httpd_req_get_url_query_str(req, q, sizeof(q));
  httpd_query_key_value(q, "s", s, sizeof(s));
  const bool ok = got == n && bluetti_voice_save(s[0] == '1', (const int16_t *)b, (size_t)n / 2);
  heap_caps_free(b);
  if (got != n) return ESP_FAIL;
  httpd_resp_set_type(req, "text/plain");
  return httpd_resp_sendstr(req, ok ? "ok" : "no");
}

// /mic: the key of the speech service for spoken commands. It goes in only: it is never shown again.
static esp_err_t h_micpage(httpd_req_t *req) {
  char k[32];
  bluetti_mic_key_hint(k, sizeof(k));
  const bool have = bluetti_mic_ready();
  std::string h = PAGE_HEAD;
  h += "<h2>Tab5 に話して操作</h2><p>左下の「話す」を押して「1号機のAC切って」「明るさ5」「テザリングをオン」のように話します。</p><p>キー：<b>" + (have ? escHtml(k) : std::string("未登録")) + "</b></p>";
  h += "<h3>1. キーを作る（Groq・無料）</h3><p><a href='https://console.groq.com/keys' target=_blank>console.groq.com/keys</a> を開いて登録し、「Create API Key」で作ったキー（gsk_ で始まる文字）をコピーします。OpenAI のキー（sk- で始まる文字、有料）も使えます。</p>"
       "<h3>2. ここに貼る</h3><p><input id=k type=password autocomplete=off style='width:100%;padding:12px;font-size:16px;box-sizing:border-box' placeholder='gsk_...'></p><button class=b onclick=\"put($('k').value)\">登録</button>";
  if (have) h += " <button class=b onclick=\"if(confirm('キーを消しますか？'))put('')\">キーを消す</button>";
  h += "<p id=m></p><p class=s>「話す」を押したあとの数秒の声だけを、そのサービスに送って文字にします。Tab5 には声も文字も残しません。キーはこの Tab5 の中だけに保存し、ログや設定のバックアップには入りません。キーは他の人に見せないでください。自宅やテザリングなど、自分の Wi-Fi で登録してください。</p>"
       "<script>const $=i=>document.getElementById(i);async function put(k){let t='';try{const r=await fetch('/mic',{method:'POST',headers:{'X-DP':'1','Content-Type':'text/plain'},body:k||' '});t=await r.text()}catch(e){}"
       "$('m').textContent=t=='ok'?(k?'登録しました。Tab5 の左下に「話す」が出ます':'消しました'):'登録できませんでした。キーの文字を確かめてください';if(t=='ok')setTimeout(()=>location.reload(),2500)}</script><p><a href='/'>戻る</a></p></body></html>";
  return sendHtml(req, h);
}
static esp_err_t h_micpost(httpd_req_t *req) {
  char x[4] = "", b[256];
  if (httpd_req_get_hdr_value_str(req, "X-DP", x, sizeof(x)) != ESP_OK) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "header");
  const int n = (int)req->content_len;
  if (n < 1 || n >= (int)sizeof(b)) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "size");
  int got = 0;
  while (got < n) {
    const int k = httpd_req_recv(req, b + got, n - got);
    if (k <= 0) return ESP_FAIL;
    got += k;
  }
  b[got] = 0;
  const bool ok = bluetti_mic_set_key(b);
  memset(b, 0, sizeof(b));
  httpd_resp_set_type(req, "text/plain");
  return httpd_resp_sendstr(req, ok ? "ok" : "no");
}

static void reg(const char *path, httpd_method_t m, esp_err_t (*fn)(httpd_req_t *)) {
  httpd_uri_t u = {};
  u.uri = path;
  u.method = m;
  u.handler = fn;
  httpd_register_uri_handler(s_httpd, &u);
}

// The name on every net the Tab5 is on: home or phone Wi-Fi, Bluetooth, USB, its own
// Wi-Fi. If a stranger really has it on one of them, mDNS takes bluetti-2: shown as it
// is, and bluetti is tried again when the net has changed.
void bluetti_web_name_tick(void) {
  if (!s_mdns) return;
  static int n = 0;
  static char net[20] = "";
  static int64_t at = 0;
  if (++n % 5) return;
  char h[64] = "";
  if (mdns_hostname_get(h) == ESP_OK && h[0] && strcmp(h, s_host)) {
    char m[120];
    snprintf(m, sizeof(m), "web: the name is now %.40s.local (%s is taken here)", h, s_host);
    snprintf(s_host, sizeof(s_host), "%s", h);
    ui_event(-1, m, "");
  }
  const int64_t now = esp_timer_get_time();
  if (bluetti_wifi_state() != BW_CONNECTED || !strcmp(net, bluetti_wifi_ip())) return;
  snprintf(net, sizeof(net), "%s", bluetti_wifi_ip());
  if (strcmp(s_host, bluetti_tab_host()) && now - at > 60000000LL) {
    at = now;
    snprintf(s_host, sizeof(s_host), "%s", bluetti_tab_host());
    mdns_hostname_set(s_host);
    ui_event(-1, "web: another net - trying the own name again", "");
  }
}
void bluetti_web_begin(void) {
  if (s_httpd) return;
  httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
  cfg.max_uri_handlers = 48;
  cfg.lru_purge_enable = true;
  cfg.stack_size = 8192;
  if (httpd_start(&s_httpd, &cfg) != ESP_OK) {
    ESP_LOGW(TAG, "httpd start failed");
    s_httpd = nullptr;
    return;
  }
  reg("/", HTTP_GET, h_root);
  reg("/shortcuts", HTTP_GET, h_shortcuts);
  reg("/api/ac", HTTP_GET, h_ac);
  reg("/api/dc", HTTP_GET, h_dc);
  reg("/api/led", HTTP_GET, h_led);
  reg("/api/extlight", HTTP_GET, h_extlight);
  reg("/api/extfreq", HTTP_GET, h_extfreq);
  reg("/api/say", HTTP_GET, h_say);
  reg("/api/status", HTTP_GET, h_status);
  reg("/api/next", HTTP_GET, h_next);
  reg("/api/show", HTTP_GET, h_show);
  reg("/api/voice", HTTP_GET, h_voice);
  reg("/api/time", HTTP_GET, h_time);
  reg("/stats", HTTP_GET, h_stats);
  reg("/settings", HTTP_GET, h_settings);
  reg("/child", HTTP_GET, h_child);
  reg("/child/log", HTTP_GET, h_childlog);
  reg("/child/stats", HTTP_GET, h_childstats);
  reg("/sd", HTTP_GET, h_sd);
  reg("/sd/file", HTTP_GET, h_sdfile);
  reg("/logs.zip", HTTP_GET, h_logszip);
  reg("/connlog", HTTP_GET, h_connlog);
  reg("/obd", HTTP_GET, h_obd);
  reg("/weather", HTTP_GET, h_weather);
  reg("/api/dump", HTTP_GET, h_dump);
  reg("/api/templog", HTTP_GET, h_templog);
  reg("/api/info", HTTP_GET, h_apiinfo);
  reg("/api/days", HTTP_GET, h_apidays);
  reg("/api/csv", HTTP_GET, h_apicsv);
  reg("/speed", HTTP_GET, h_speed);
  reg("/voice", HTTP_GET, h_voicepage);
  reg("/mic", HTTP_GET, h_micpage);
  reg("/mic", HTTP_POST, h_micpost);
  reg("/voice", HTTP_POST, h_voicepost);
  reg("/speed/net", HTTP_GET, h_speednet);
  reg("/speed/c6", HTTP_GET, h_speedc6);
  reg("/speed/data", HTTP_GET, h_speeddata);

  if (!s_mdns && mdns_init() == ESP_OK) {
    // another Tab5 on this Wi-Fi may already be bluetti.local: then bluetti-2, -3 ...
    // (the name in use is shown on SIRI / WEB and given to the CoreS3 children)
    snprintf(s_host, sizeof(s_host), "%s", bluetti_tab_host());
    for (int n = 5; n <= 9; n++) {  // -2 to -4 belong to the Tab5s with those numbers
      esp_ip4_addr_t a = {};
      if (mdns_query_a(s_host, 1000, &a) != ESP_OK || a.addr == 0) break;
      char me[20];
      snprintf(me, sizeof(me), IPSTR, IP2STR(&a));
      if (!strcmp(me, bluetti_wifi_ip())) break;
      snprintf(s_host, sizeof(s_host), "bluetti-%d", n);
    }
    if (strcmp(s_host, bluetti_tab_host())) ESP_LOGW(TAG, "%s.local is taken: using %s.local", bluetti_tab_host(), s_host);
    mdns_hostname_set(s_host);
    mdns_instance_name_set("BLUETTI Tab5");
    mdns_service_add(nullptr, "_http", "_tcp", 80, nullptr, 0);
    s_mdns = true;
    char m[64];
    snprintf(m, sizeof(m), "web: the name is %s.local", s_host);
    ui_event(-1, m, "");
  }
  ESP_LOGI(TAG, "web up: http://%s.local/  (%s)", s_host, bluetti_wifi_ip());
}
