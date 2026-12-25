// g++ -std=c++17 -I main scripts/test_say.cpp -o t && ./t
#include <cstdio>
#include <cstring>
#include <vector>
#include "say_logic.h"
static int bad = 0;
#define CK(x) do { if (!(x)) { printf("NG %d: %s\n", __LINE__, #x); bad++; } } while (0)
using K = SayCmd;
static std::string show(const SayCmd &c) { char b[80]; snprintf(b, 80, "%d %c%d-%d %s %d L%d", c.kind, c.dev ? c.dev : '.', c.devNo, c.unit, c.ac ? "AC" : "DC", c.on, c.level); return b; }
static void out(const char *t, int unit, bool ac, bool on, char dev = 0, int dn = 0) {
  const SayCmd c = say_parse(t);
  if (c.kind != K::OUT || c.unit != unit || c.ac != ac || c.on != on || c.dev != dev || (dev && c.devNo != dn)) { printf("NG %s -> %s\n", t, show(c).c_str()); bad++; }
}
static void is(const char *t, K::Kind k, int level = -1, int unit = 0) {
  const SayCmd c = say_parse(t);
  if (c.kind != k || (k != K::NONE && (c.level != level || c.unit != unit))) { printf("NG %s -> %s\n", t, show(c).c_str()); bad++; }
}
int main() {
  out("1号機のAC切って", 1, true, false); out("1号機の AC を切って。", 1, true, false); out("一号機のACをオフにして", 1, true, false);
  out("いち合機のエーシーをオフ", 1, true, false); out("12号機、DCをつけて", 12, false, true); out("十三号機DCオン", 13, false, true);
  out("ACオン", 0, true, true); out("ＤＣ　オフ", 0, false, false); out("ディーシーを入れて", 0, false, true); out("11号機のAC入れて", 11, true, true);
  out("サブ1の2号機のACを消して", 2, true, false, 'C', 1); out("タブ2の1号機、ACオン", 1, true, true, 'T', 2); out("２号機のＡＣを止めて", 2, true, false); out("三号機のacをonにして", 3, true, true);
  out("2ごうきのAC切って", 2, true, false);
  is("全部のACを切って", K::OUT_ALL);
  out("2番のDCオン", 2, false, true); out("2番目のDCつけて", 2, false, true); out("二台目のDCつけて", 2, false, true); out("2号のDCをオン", 2, false, true); out("ACを1号機だけ切って", 1, true, false); out("1号機のAC電源を落としといて", 1, true, false);
  out("1号機のコンセント切って", 1, true, false); out("3号機のシガーつけて", 3, false, true); out("1号機のACを使えるようにして", 1, true, true); out("サブ1の2番のAC切って", 2, true, false, 'C', 1);
  is("2のDCオン", K::NONE); is("AC2をオン", K::NONE); is("ACを5分後に切って", K::NONE); is("1号機のACを10分後に切って", K::NONE); is("1号機切って", K::NONE); is("1号機の電源切って", K::NONE); is("次の号機のAC切って", K::NONE); is("全号機のACオフ", K::OUT_ALL);
  is("明るさを半分に", K::LIGHT, 5); is("真っ暗にして", K::LIGHT, 0); is("3号機の充電どう？", K::STATUS, -1, 3);
  is("1号機のAC切らないで", K::NONE); is("ACオンオフ", K::NONE); is("ACとDCを切って", K::NONE); is("1号機と2号機のAC切って", K::NONE); is("号機のACを切って", K::NONE); is("AC", K::NONE);
  is("全部切って", K::NONE); is("切って", K::NONE); is("ご視聴ありがとうございました", K::NONE); is("", K::NONE); is("サブのACを切って", K::NONE); is("1号機の全部のACを切って", K::NONE);
  is("明るさ5", K::LIGHT, 5); is("明るさを10にして", K::LIGHT, 10); is("明るさ八", K::LIGHT, 8); is("照明を消して", K::LIGHT, 0); is("消灯", K::LIGHT, 0); is("電気つけて", K::LIGHT, -1); is("ライトをつけて", K::LIGHT, -1); is("明るさ0", K::LIGHT, 0); is("明るさ50", K::NONE);
  is("もっと明るくして", K::LIGHT_STEP, 1); is("少し暗く", K::LIGHT_STEP, -1); is("1号機のライトをつけて", K::NONE);
  is("残量は？", K::STATUS); is("3号機の残りは何パーセント", K::STATUS, -1, 3); is("2号機", K::SHOW, -1, 2); is("次の号機", K::NEXT); is("次", K::NEXT);
  for (auto x : {"iPhoneどこ", "アイフォンはどこですか？", "スマホが見つからない", "携帯を鳴らして。", "iPhone を探して"}) CK(say_parse(x).kind == K::FIND);
  for (auto x : {"iPhoneを鳴らさないで", "スマホの電池", "ACどこ", "携帯の音を止めて", "iPhoneのテザリングをオン"}) CK(say_parse(x).kind != K::FIND);
  { SayCmd c = say_parse("テザリングをオンにして"); CK(c.kind == K::HOT && c.on); c = say_parse("インターネット共有を切って"); CK(c.kind == K::HOT && !c.on); c = say_parse("テザリング"); CK(c.kind == K::HOT && c.on); }
  std::string s;
  CK(say_json("{\"text\":\" 1号機のAC\",\"x\":1}", &s) && s == " 1号機のAC"); CK(say_json("{\"text\": \"\\u0041C\\u5207\\u3063\\u3066 \\\"a\\\"\"}", &s) && s == "AC切って \"a\""); CK(!say_json("{\"error\":1}", &s) && !say_json("{\"text\":\"abc", &s) && !say_json("{\"text\":\"\\u12", &s));
  // the end of a sentence
  auto run = [&](float noise, float voice, int from, int to, int len, int *endAt) {
    SayEnd e; srand(3); *endAt = -1;
    for (int f = 0; f < len; f++) { int16_t x[320]; for (int i = 0; i < 320; i++) { float v = noise * ((rand() % 2001) / 1000.0f - 1); if (f >= from && f < to && !((f - from) % 25 > 19)) v += voice * sinf(i * 0.2f); x[i] = (int16_t)v; } if (e.step(x, 320)) { *endAt = f; break; } }
    return e.spoke;
  };
  int at;
  CK(run(60, 2500, 30, 100, 400, &at) && at > 130 && at < 160);
  CK(run(400, 5000, 30, 120, 400, &at) && at > 150 && at < 190);
  CK(run(30, 500, 40, 90, 400, &at) && at > 0);
  CK(!run(60, 0, 0, 0, 400, &at) && at < 0);
  CK(!run(60, 6000, 0, 8, 400, &at));  // only the click
  srand(1); static const char *const W[] = {"1", "号機", "AC", "オフ", "切", "明るさ", "十", "子機", "タブ", "の", "\\u30", "\"", "text"};
  for (int k = 0; k < 100000; k++) { std::string r; for (int i = rand() % 9; i > 0; i--) r += W[rand() % 13]; say_parse(r); say_json(("{\"text\":\"" + r).c_str(), &s); }
  puts(bad ? "FAILED" : "say all OK"); return bad != 0;
}
