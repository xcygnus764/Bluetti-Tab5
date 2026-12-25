// What was said to the Tab5 -> what to do. Text from a speech recogniser, Japanese.
// Pure logic, run on a PC by scripts/test_say.cpp.
#pragma once
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <initializer_list>
struct SayCmd {
  enum Kind { NONE, OUT, OUT_ALL, SHOW, STATUS, NEXT, LIGHT, LIGHT_STEP, HOT, FIND } kind = NONE;
  char dev = 0;    // 0 this Tab5's own, 'C' a CoreS3, 'T' another Tab5
  int devNo = 0;
  int unit = 0;    // 0 = the one on the screen
  bool ac = true, on = false;
  int level = -1;  // LIGHT: 0-10, -1 = on as last time; LIGHT_STEP: +1 / -1
};
static inline void say_repl(std::string &s, const char *a, const char *b) {
  const std::string A = a, B = b;
  for (size_t p = 0; (p = s.find(A, p)) != std::string::npos; p += B.size()) s.replace(p, A.size(), B);
}
static inline bool say_has(const std::string &t, std::initializer_list<const char *> w) {
  for (auto x : w) if (t.find(x) != std::string::npos) return true;
  return false;
}
static inline std::string say_norm(std::string t) {
  static const char *const R[][2] = {
      {"０", "0"}, {"１", "1"}, {"２", "2"}, {"３", "3"}, {"４", "4"}, {"５", "5"}, {"６", "6"}, {"７", "7"}, {"８", "8"}, {"９", "9"},
      {"Ａ", "A"}, {"Ｃ", "C"}, {"Ｄ", "D"}, {" ", ""}, {"　", ""}, {"、", ""}, {"。", ""}, {",", ""}, {".", ""}, {"！", ""}, {"!", ""}, {"？", ""}, {"?", ""}, {"・", ""},
      {"エーシー", "AC"}, {"エイシー", "AC"}, {"エーシ", "AC"}, {"えーしー", "AC"}, {"交流", "AC"}, {"コンセント", "AC"}, {"シガーソケット", "DC"}, {"シガー", "DC"}, {"ディーシー", "DC"}, {"ディシー", "DC"}, {"デーシー", "DC"}, {"デイシー", "DC"}, {"でぃーしー", "DC"}, {"直流", "DC"},
      {"ac", "AC"}, {"Ac", "AC"}, {"dc", "DC"}, {"Dc", "DC"}, {"BC", "DC"},
      {"号器", "号機"}, {"合機", "号機"}, {"合気", "号機"}, {"号期", "号機"}, {"号記", "号機"}, {"合計機", "号機"}, {"ごうき", "号機"}, {"ゴウキ", "号機"}, {"号車", "号機"}, {"番機", "号機"},
      {"転倒", "点灯"}, {"店頭", "点灯"}, {"商店", "消灯"}, {"サブ", "子機"}, {"さぶ", "子機"}, {"こき", "子機"}, {"タブ", "タブ"}, {"たぶ", "タブ"}, {"Tab5の", "タブ"}, {"T", "タブ"}};
  for (auto &r : R) say_repl(t, r[0], r[1]);
  return t;
}
// the number that ends just before byte p: "12", "十二", "いち"; -1 none
static inline int say_numBefore(const std::string &t, size_t p) {
  size_t b = p;
  while (b > 0 && t[b - 1] >= '0' && t[b - 1] <= '9') b--;
  if (b < p) return atoi(t.substr(b, p - b).c_str());
  static const struct { const char *w; int n; } W[] = {
      {"十一", 11}, {"十二", 12}, {"十三", 13}, {"じゅういち", 11}, {"じゅうに", 12}, {"じゅうさん", 13}, {"十", 10}, {"じゅう", 10}, {"一", 1}, {"二", 2}, {"三", 3}, {"四", 4}, {"五", 5}, {"六", 6}, {"七", 7}, {"八", 8}, {"九", 9},
      {"いち", 1}, {"に", 2}, {"さん", 3}, {"よん", 4}, {"ご", 5}, {"ろく", 6}, {"なな", 7}, {"はち", 8}, {"きゅう", 9}, {"ワン", 1}, {"ツー", 2}, {"スリー", 3}};
  for (auto &w : W) {
    const size_t l = std::string(w.w).size();
    if (p >= l && !t.compare(p - l, l, w.w)) return w.n;
  }
  return -1;
}
static inline int say_numAfter(const std::string &t, size_t p) {
  if (p < t.size() && t[p] >= '0' && t[p] <= '9') return atoi(t.c_str() + p);
  static const struct { const char *w; int n; } W[] = {{"十", 10}, {"じゅう", 10}, {"一", 1}, {"二", 2}, {"三", 3}, {"四", 4}, {"五", 5}, {"六", 6}, {"七", 7}, {"八", 8}, {"九", 9}, {"ゼロ", 0},
                                                       {"いち", 1}, {"に", 2}, {"さん", 3}, {"よん", 4}, {"ご", 5}, {"ろく", 6}, {"なな", 7}, {"はち", 8}, {"きゅう", 9}, {"ワン", 1}, {"ツー", 2}};
  for (auto &w : W) if (!t.compare(p, std::string(w.w).size(), w.w)) return w.n;
  return -1;
}
static inline SayCmd say_parse(const std::string &text) {
  SayCmd c;
  const std::string t = say_norm(text);
  // "iPhoneどこ", "スマホが見つからない", "携帯を鳴らして"
  if (say_has(t, {"iPhone", "iphone", "IPhone", "アイフォン", "アイホン", "スマホ", "スマートフォン", "携帯", "ケータイ"}) &&
      say_has(t, {"どこ", "何処", "探し", "さがし", "探す", "捜", "鳴らし", "ならし", "鳴らす", "見つから", "みつから", "なくした", "無くした", "見当たら"}) &&
      !say_has(t, {"ないで", "しない", "やめ", "止め", "とめ", "取り消", "キャンセル"})) {
    c.kind = SayCmd::FIND;
    return c;
  }
  // "切らないで", "オフにしない": never guessed at
  if (say_has(t, {"ないで", "しない", "らない", "やめて", "やめろ", "取り消", "キャンセル"})) return c;
  const bool off = say_has(t, {"オフ", "おふ", "OFF", "Off", "off", "切", "きって", "止め", "とめて", "停止", "消", "落と", "おとし", "オフ"}) || say_has(t, {"けして"});
  const bool on = say_has(t, {"オン", "おん", "ON", "On", "on", "入れ", "いれて", "点け", "付け", "つけ", "点灯", "開始", "使えるように", "起動"});
  if (size_t p = t.find("子機"); p != std::string::npos) { c.dev = 'C'; c.devNo = say_numAfter(t, p + 6); }
  else if (size_t q = t.find("タブ"); q != std::string::npos) { c.dev = 'T'; c.devNo = say_numAfter(t, q + 6); }
  if (c.dev && c.devNo < 1) return SayCmd();
  // "2号機", "2号", "2番", "2番目", "2台目": all name a unit
  int marks = 0, digits = 0;
  bool open = false;  // "号機" without a number
  for (size_t p = 0; p + 2 < t.size(); p++) {
    const bool go = !t.compare(p, 3, "号"), ban = !t.compare(p, 3, "番"), dai = !t.compare(p, 6, "台目");
    if (!go && !ban && !dai) continue;
    const int n = say_numBefore(t, p);
    if (n < 1) {
      const bool all = p >= 3 && !t.compare(p - 3, 3, "全");
      if (go && !all) open = true;
      continue;
    }
    if (marks && n != c.unit) return SayCmd();  // two units: not guessed at
    c.unit = n;
    marks++;
    if (p > 0 && t[p - 1] >= '0' && t[p - 1] <= '9') digits++;
  }
  if (open && !marks) {
    if (say_has(t, {"次", "つぎ"}) && !on && !off) { c.kind = SayCmd::NEXT; return c; }
    return SayCmd();  // a unit was named, but which?
  }
  if (c.dev) for (size_t p = t.find(c.dev == 'C' ? "子機" : "タブ") + 6; p < t.size() && t[p] >= '0' && t[p] <= '9'; p++) if (p + 1 >= t.size() || t[p + 1] < '0' || t[p + 1] > '9') digits++;
  int groups = 0;
  for (size_t p = 0; p < t.size(); p++) if (t[p] >= '0' && t[p] <= '9' && (p == 0 || t[p - 1] < '0' || t[p - 1] > '9')) groups++;
  const bool ac = t.find("AC") != std::string::npos, dc = t.find("DC") != std::string::npos;
  if (say_has(t, {"テザリング", "デザリング", "インターネット共有", "ホットスポット"})) {
    if (on && off) return SayCmd();
    c.kind = SayCmd::HOT;
    c.on = !off;
    return c;
  }
  if (ac || dc) {
    if (ac && dc) return SayCmd();
    if (groups > digits) return SayCmd();  // a number that names no unit: never the one on the screen instead
    if (on == off) {
      if (!on && say_has(t, {"残", "何", "状態"})) { c.kind = SayCmd::STATUS; return c; }
      return SayCmd();
    }
    const bool all = say_has(t, {"全部", "ぜんぶ", "全て", "すべて", "全号機", "全機"});
    if (all && (marks || c.dev)) return SayCmd();
    c.kind = all ? SayCmd::OUT_ALL : SayCmd::OUT;
    c.ac = ac;
    c.on = on;
    return c;
  }
  if (say_has(t, {"明るさ", "照明", "ライト", "明かり", "あかり", "電気", "点灯", "消灯", "明るく", "暗く", "真っ暗"})) {
    if (marks) return SayCmd();  // the light on the units themselves is not switched this way
    c = SayCmd();
    size_t p = std::string::npos;
    for (auto w : {"明るさ", "照明", "ライト", "明かり", "あかり"}) if ((p = t.find(w)) != std::string::npos) { p += std::string(w).size(); break; }
    int n = -1;
    if (p != std::string::npos) {
      for (auto w : {"を", "は"}) if (!t.compare(p, 3, w)) p += 3;
      n = say_numAfter(t, p);
    }
    if (n >= 0 && n <= 10) { c.kind = SayCmd::LIGHT; c.level = n; }
    else if (n > 10) return SayCmd();
    else if (say_has(t, {"最大", "全開"})) { c.kind = SayCmd::LIGHT; c.level = 10; }
    else if (say_has(t, {"半分"})) { c.kind = SayCmd::LIGHT; c.level = 5; }
    else if ((off && !on) || say_has(t, {"真っ暗"})) { c.kind = SayCmd::LIGHT; c.level = 0; }
    else if (say_has(t, {"明るく"})) { c.kind = SayCmd::LIGHT_STEP; c.level = 1; }
    else if (say_has(t, {"暗く"})) { c.kind = SayCmd::LIGHT_STEP; c.level = -1; }
    else if (on && !off) c.kind = SayCmd::LIGHT;
    return c;
  }
  if (on || off) return SayCmd();  // on / off of what?
  if (say_has(t, {"残量", "残り", "ざんりょう", "バッテリー", "電池", "パーセント", "%", "状態", "どのくらい", "どれくらい", "どれぐらい", "充電"})) { c.kind = SayCmd::STATUS; return c; }
  if (marks || (c.dev && c.devNo > 0)) { c.kind = SayCmd::SHOW; return c; }
  if (say_has(t, {"次", "つぎ"})) { c.kind = SayCmd::NEXT; return c; }
  return SayCmd();
}
// "text" of a JSON answer, with \uXXXX; false: none
static inline bool say_json(const char *j, std::string *out) {
  const char *p = strstr(j, "\"text\"");
  if (!p || !(p = strchr(p + 6, ':'))) return false;
  while (*++p == ' ' || *p == '\n') {}
  if (*p != '"') return false;
  out->clear();
  unsigned hi = 0;
  for (p++; *p && *p != '"'; p++) {
    if (*p != '\\') { *out += *p; continue; }
    if (!*++p) return false;
    if (*p == 'n' || *p == 't' || *p == 'r') { *out += ' '; continue; }
    if (*p != 'u') { *out += *p; continue; }
    unsigned v = 0;
    for (int i = 0; i < 4; i++) {
      const char c = *++p;
      if (!c) return false;
      const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
      if (d < 0) return false;
      v = v * 16 + d;
    }
    if (v >= 0xD800 && v < 0xDC00) { hi = v; continue; }
    if (v >= 0xDC00 && v < 0xE000) { if (!hi) continue; v = 0x10000 + ((hi - 0xD800) << 10) + (v - 0xDC00); }
    hi = 0;
    if (v < 0x80) *out += (char)v;
    else if (v < 0x800) { *out += (char)(0xC0 | v >> 6); *out += (char)(0x80 | (v & 63)); }
    else if (v < 0x10000) { *out += (char)(0xE0 | v >> 12); *out += (char)(0x80 | (v >> 6 & 63)); *out += (char)(0x80 | (v & 63)); }
    else { *out += (char)(0xF0 | v >> 18); *out += (char)(0x80 | (v >> 12 & 63)); *out += (char)(0x80 | (v >> 6 & 63)); *out += (char)(0x80 | (v & 63)); }
  }
  return *p == '"';
}
// Fed with 20 ms pieces of 16 kHz sound: has somebody spoken, and is the sentence over?
struct SayEnd {
  float floor = 0, floor0 = 0;  // floor0: known beforehand
  int n = 0, loud = 0, quiet = 0, first = -1;
  bool spoke = false;
  float level = 0;
  bool step(const int16_t *x, int k) {  // true: finished
    double e = 0, m = 0;
    for (int i = 0; i < k; i++) m += x[i];
    m /= k;
    for (int i = 0; i < k; i++) e += (x[i] - m) * (x[i] - m);
    level = (float)sqrt(e / k);
    n++;
    if (n <= 10) return false;  // the button's own click
    if (n == 11) floor = floor0 > 0 ? floor0 : level;
    if (level < floor) floor = level;
    else floor += (level - floor) * (spoke ? 0.0005f : 0.004f);
    const float hi = floor * 3 > 120 ? floor * 3 : 120, lo = floor * 1.8f > 80 ? floor * 1.8f : 80;
    if (level > hi) { if (!loud) first = first < 0 ? n : first; loud++; quiet = 0; }
    else if (level < lo) { quiet++; if (!spoke && quiet > 8) { loud = 0; first = -1; } }
    if (loud >= 6) spoke = true;
    return spoke && quiet >= 45;
  }
};
