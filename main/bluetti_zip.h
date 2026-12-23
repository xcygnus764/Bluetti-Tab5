// Writing a ZIP (deflate, with the ROM's miniz) to any sink, a piece at a time, and
// the list of log files a tester would send. Used by the web page /logs.zip
// and by sending the logs to Discord.
#pragma once
#include "bluetti_sdpath.h"
#include <dirent.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <algorithm>
#include <string>
#include <vector>
#include "esp_rom_crc.h"
#include "miniz.h"  // ROM deflate (tdefl), no flash code
#include "esp_heap_caps.h"
#include "bluetti_ble.h"
#include "bluetti_dpc.h"

struct ZipW {
  bool (*sink)(void *ctx, const void *p, size_t n) = nullptr;  // false: stop
  void *ctx = nullptr;
  uint32_t off = 0;
  bool ok = true;
  struct Ent { std::string name; uint32_t crc, size, csize, off; uint16_t tm, dt, meth; };
  std::vector<Ent> ents;
  // Deflate state (~100 KB) in PSRAM; if it can't be had, entries are stored.
  tdefl_compressor *dz = nullptr;
  bool deflate = false;
  bool useDeflate = false;  // opt in: the deflate code needs several KB more stack
  uint32_t csz = 0;
  static mz_bool zput(const void *p, int n, void *u) {
    ZipW *z = (ZipW *)u;
    z->put(p, n);
    z->csz += n;
    return z->ok;
  }
  ~ZipW() { if (dz) heap_caps_free(dz); }
  void put(const void *p, size_t n) {
    if (ok && n && !sink(ctx, p, n)) ok = false;
    off += n;
  }
  static void u16(uint8_t *b, uint16_t v) { b[0] = v; b[1] = v >> 8; }
  static void u32(uint8_t *b, uint32_t v) { b[0] = v; b[1] = v >> 8; b[2] = v >> 16; b[3] = v >> 24; }
  static void dos(time_t t, uint16_t *tm, uint16_t *dt) {
    struct tm x;
    if (t <= 0 || !localtime_r(&t, &x) || x.tm_year < 80) { *tm = 0; *dt = (1 << 5) | 1; return; }
    *tm = (x.tm_hour << 11) | (x.tm_min << 5) | (x.tm_sec / 2);
    *dt = ((x.tm_year - 80) << 9) | ((x.tm_mon + 1) << 5) | x.tm_mday;
  }
  void begin(const std::string &name, time_t mt) {
    Ent e{name, 0, 0, 0, off, 0, 0, 0};
    dos(mt, &e.tm, &e.dt);
    // Room for the larger (non TDEFL_LESS_MEMORY) layout too, in case the ROM was
    // built that way: a too-small block here would be overwritten silently.
    if (useDeflate && !dz)
      dz = (tdefl_compressor *)heap_caps_calloc(1, sizeof(tdefl_compressor) > 400000 ? sizeof(tdefl_compressor) : 400000,
                                                MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    deflate = useDeflate && dz && tdefl_init(dz, zput, this, 32 | TDEFL_GREEDY_PARSING_FLAG) == TDEFL_STATUS_OKAY;
    csz = 0;
    uint8_t h[30] = {0x50, 0x4b, 0x03, 0x04};
    u16(h + 4, 20);
    u16(h + 6, 0x0008);  // sizes and CRC follow the data
    e.meth = deflate ? 8 : 0;
    u16(h + 8, e.meth);
    u16(h + 10, e.tm);
    u16(h + 12, e.dt);
    u16(h + 26, (uint16_t)name.size());
    put(h, 30);
    put(name.data(), name.size());
    ents.push_back(e);
  }
  void data(const void *p, size_t n) {
    Ent &e = ents.back();
    e.crc = esp_rom_crc32_le(e.crc, (const uint8_t *)p, n);
    e.size += n;
    if (!deflate) { put(p, n); csz += n; return; }
    if (ok && tdefl_compress_buffer(dz, p, n, TDEFL_NO_FLUSH) < 0) ok = false;
  }
  void end() {
    Ent &e = ents.back();
    if (deflate && ok && tdefl_compress_buffer(dz, nullptr, 0, TDEFL_FINISH) != TDEFL_STATUS_DONE) ok = false;
    e.csize = csz;
    uint8_t d[16] = {0x50, 0x4b, 0x07, 0x08};
    u32(d + 4, e.crc);
    u32(d + 8, e.csize);
    u32(d + 12, e.size);
    put(d, 16);
  }
  void finish() {
    uint32_t cd = off;
    for (const Ent &e : ents) {
      uint8_t c[46] = {0x50, 0x4b, 0x01, 0x02};
      u16(c + 4, 20);
      u16(c + 6, 20);
      u16(c + 8, 0x0008);
      u16(c + 10, e.meth);
      u16(c + 12, e.tm);
      u16(c + 14, e.dt);
      u32(c + 16, e.crc);
      u32(c + 20, e.csize);
      u32(c + 24, e.size);
      u16(c + 28, (uint16_t)e.name.size());
      u32(c + 42, e.off);
      put(c, 46);
      put(e.name.data(), e.name.size());
    }
    uint8_t z[22] = {0x50, 0x4b, 0x05, 0x06};
    u16(z + 8, (uint16_t)ents.size());
    u16(z + 10, (uint16_t)ents.size());
    u32(z + 12, off - cd);
    u32(z + 16, cd);
    put(z, 22);
  }
};

// The logs: restart / operation history, OBD log, register surveys, frame logs
// and the last 3 days of 1-minute records. Never the settings backup (Wi-Fi
// passwords) or screenshots (large).
static inline std::vector<std::string> bluetti_log_files() {
  std::vector<std::string> files, days;
  for (const char *dir : {SD_LOGS, SD_DATA, SD_ROOT})
  if (DIR *d = opendir(dir)) {
    while (struct dirent *e = readdir(d)) {
      const char *n = e->d_name;
      size_t L = strlen(n);
      bool txt = L >= 5 && strcasecmp(n + L - 4, ".txt") == 0;
      bool csv = L >= 5 && strcasecmp(n + L - 4, ".csv") == 0;
      (void)csv;
      if (txt && (strcasecmp(n, "boot.txt") == 0 || strcasecmp(n, "events.txt") == 0 ||
                       strncasecmp(n, "obdlog", 6) == 0 || strncasecmp(n, "regdump", 7) == 0 ||
                       strncasecmp(n, "flog", 4) == 0))
        files.push_back(n);
    }
    closedir(d);
  }
  days = sd_day_files();  // DATA/YYYY/MM/YYYYMMDD.CSV
  std::sort(days.begin(), days.end(), [](const std::string &a, const std::string &b) { return strcasecmp(a.c_str(), b.c_str()) < 0; });
  for (size_t i = days.size() > 3 ? days.size() - 3 : 0; i < days.size(); i++) files.push_back(days[i]);
  return files;
}

// Everything into one ZIP: the connection log (given, from memory) and the files.
static inline void bluetti_log_zip(ZipW &z, const char *connlog, int connlen) {
  time_t now = time(nullptr);
  z.begin("CONNLOG.TXT", now);
  if (connlen > 0) z.data(connlog, connlen);
  z.end();
  {  // registered units and the devices heard nearby, as they are now
    std::string t = "REGISTERED\n";
    for (int i = 0; i < BLUETTI_MAX_UNITS; i++) {
      if (!bluetti_ble_slot_valid(i)) continue;
      char nm[24];
      bluetti_ble_slot_name(i, nm, sizeof(nm));
      bluetti_live_t L;
      bluetti_ble_get_live(i, &L);
      char line[128];
      snprintf(line, sizeof(line), "  unit %d  %-16s %s  soc %d%%  model %s\n", i + 1, nm[0] ? nm : "?",
               L.connected ? "connected   " : "not connected", L.soc, L.model[0] ? L.model : "-");
      t += line;
    }
    t += "\nNEARBY (advertised name, address, signal, which unit, in use by another device, heard now by, last heard)\n";
    t += "  A unit that is connected to this Tab5 stops advertising, so it shows as not heard now.\n";
    int n = bluetti_ble_nearby_count();
    for (int i = 0; i < n; i++) {
      char mac[24] = "", nm[40] = "";
      int rssi = 0, inUse = -1;
      bool reg = false;
      if (!bluetti_ble_nearby_get(i, mac, sizeof(mac), nm, sizeof(nm), &rssi, &reg, &inUse)) continue;
      int via = bluetti_ble_nearby_via(i);
      int sl = bluetti_ble_nearby_slot(i), age = bluetti_ble_nearby_age_s(i);
      char who[40] = "not registered", heard[24], ago[16] = "?";
      if (reg && sl >= 0) {
        char un[24] = "";
        bluetti_ble_slot_name(sl, un, sizeof(un));
        snprintf(who, sizeof(who), "unit %d %s", sl + 1, un);
      }
      snprintf(heard, sizeof(heard), "%s%s%s", (via & 1) ? "Tab5 " : "", (via & 2) ? "CoreS3" : "", via ? "" : "-");
      if (age >= 0) snprintf(ago, sizeof(ago), "%ds ago", age);
      char line[200];
      snprintf(line, sizeof(line), "  %-18s %s  %4d dBm  %-20s  %-7s  %-12s  %s\n", nm[0] ? nm : "?", mac, rssi, who,
               inUse == 1 ? "in use" : inUse == 0 ? "free" : "unknown", heard, ago);
      t += line;
    }
    if (!n) t += "  (none heard)\n";
    t += "\nOTHER BRANDS (only listened to, never connected; serial: model part only)\n";
    int on = bluetti_ble_other_count();
    for (int i = 0; i < on; i++) {
      char line[160];
      if (bluetti_ble_other_get(i, line, sizeof(line))) t += line;
    }
    if (!on) t += "  (none heard)\n";
    z.begin("NEARBY.TXT", now);
    z.data(t.data(), t.size());
    z.end();
  }
  bluetti_dpc_logs_fetch(25000);  // the CoreS3s linked over Bluetooth: their logs come along
  for (int k = 0; k < bluetti_dpc_count(); k++) {
    const char *p = nullptr;
    int n = bluetti_dpc_log_get(k, &p);
    if (n <= 0) continue;
    char nm[24];
    snprintf(nm, sizeof(nm), "CORES3_%d.TXT", bluetti_dpc_num(k));
    z.begin(nm, now);
    z.data(p, n);
    z.end();
  }
  char *buf = (char *)heap_caps_malloc(2048, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);  // not internal RAM
  if (!buf) { z.finish(); return; }
  for (const std::string &n : bluetti_log_files()) {
    char full[300];
    sd_path(full, sizeof(full), n.c_str());
    struct stat st;
    FILE *f = fopen(full, "rb");
    if (!f) continue;
    z.begin(n, stat(full, &st) == 0 ? st.st_mtime : 0);
    size_t r;
    while (z.ok && (r = fread(buf, 1, 2048, f)) > 0) z.data(buf, r);
    fclose(f);
    z.end();
    if (!z.ok) break;
  }
  free(buf);
  z.finish();
}
