// Which tasks run and what they take, for the TASKS screen. Pure logic: scripts/test_tasks.cpp
#pragma once
#include <stdint.h>
#include <string.h>
#define TV_MAX 72
struct TvRow { char name[17]; uint32_t id, run; int stack; int8_t core; uint16_t pm; };  // pm: thousandths of one core
struct TvPrev { uint32_t id, run; };
// share of one core since the last look, the busiest first; the idle tasks give what is free
struct TaskView {
  TvPrev prev[TV_MAX];
  int nPrev = 0;
  uint32_t lastTotal = 0;
  bool have = false;
  int busy[2] = {-1, -1};  // thousandths
  int step(TvRow *r, int n, uint32_t total) {
    const uint32_t dt = total - lastTotal;
    static TvPrev now[TV_MAX];
    if (n > TV_MAX) n = TV_MAX;
    int m = 0;
    busy[0] = busy[1] = -1;
    for (int i = 0; i < n; i++) {
      uint32_t d = 0;
      bool seen = false;
      for (int k = 0; k < nPrev; k++) if (prev[k].id == r[i].id) { d = r[i].run - prev[k].run; seen = true; }
      if (!seen) d = r[i].run <= dt ? r[i].run : 0;  // began since
      now[i] = {r[i].id, r[i].run};
      const uint32_t pm = have && dt ? (uint32_t)((uint64_t)d * 1000 / dt) : 0;
      r[i].pm = (uint16_t)(pm > 1000 ? 1000 : pm);
      if (!strncmp(r[i].name, "IDLE", 4)) {
        const int c = r[i].name[4] == '1' ? 1 : 0;
        if (have && dt) busy[c] = 1000 - r[i].pm;
        continue;
      }
      if (m != i) r[m] = r[i];
      m++;
    }
    memcpy(prev, now, sizeof(TvPrev) * n);
    nPrev = n;
    lastTotal = total;
    have = true;
    for (int i = 1; i < m; i++) {  // few: by insertion; the same share: by name, so that rows keep still
      const TvRow t = r[i];
      int k = i;
      while (k > 0 && (r[k - 1].pm < t.pm || (r[k - 1].pm == t.pm && strcmp(r[k - 1].name, t.name) > 0))) { r[k] = r[k - 1]; k--; }
      r[k] = t;
    }
    return m;
  }
};
static inline const char *tv_what(const char *n) {
  static const char *const W[][2] = {  // the start of the name -> what it does
      {"bluetti_poll_s3", "units over the dongle / sub unit"}, {"bluetti_poll", "units over the Tab5's radio"}, {"dongle_ble", "Bluetooth dongle"},
      {"dongle", "Bluetooth dongle"}, {"nimble", "Bluetooth of the Tab5"}, {"dpc", "link with Tab5s / StickS3"}, {"mic", "voice command"},
      {"dl_mc", "listening for the name"}, {"voice", "speaker"}, {"snd", "speaker"}, {"tab5_audio", "microphone / speaker"}, {"audio", "microphone / speaker"},
      {"ui", "screen"}, {"gui", "screen"}, {"main", "screen"}, {"tab5 int", "touch"}, {"tab5_cam", "light sensor (camera)"}, {"als", "light sensor (camera)"},
      {"isp", "light sensor (camera)"}, {"tether", "waking the hotspot"}, {"tiT", "network"}, {"httpd", "browser pages"}, {"mdns", "bluetti.local"},
      {"wifi", "Wi-Fi"}, {"share", "sharing the net"}, {"sdio", "link to the C6 (radio)"}, {"rpc", "link to the C6 (radio)"}, {"hosted", "link to the C6 (radio)"},
      {"c6", "link to the C6 (radio)"}, {"usb", "USB"}, {"USB", "USB"}, {"cdc", "USB"}, {"relay", "sub unit on USB"}, {"obd", "OBD"},
      {"weather", "outside temperature"}, {"ota", "update"}, {"subfw", "writing a stick / CoreS3"}, {"logsend", "sending logs"},
      {"esp_timer", "timers"}, {"Tmr", "timers"}, {"sys_evt", "events"}, {"ipc", "between the cores"}};
  for (auto &w : W) if (!strncmp(n, w[0], strlen(w[0]))) return w[1];
  return "-";
}
