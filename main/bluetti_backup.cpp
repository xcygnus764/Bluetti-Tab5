#include "bluetti_backup.h"

#include <cstdio>
#include <cstdint>
#include <cstring>

#include "esp_log.h"
#include "esp_timer.h"
#include "nvs.h"

static const char *TAG = "bluetti_bak";
static const char *PATH = "/sdcard/settings.bak";  // 8.3 name (FATFS LFN is off)
static const char MAGIC[8] = {'B', 'T', '5', 'C', 'F', 'G', 1, 0};

// Which NVS entries make up "settings". Logs (stats/CSV) are deliberately left out.
struct Entry {
  const char *ns;
  const char *key;
  char type;  // 'b' blob, 's' string, 'i' int32
};
static const Entry ENTRIES[] = {
    {"btslots", "s0", 'b'}, {"btslots", "s1", 'b'}, {"btslots", "s2", 'b'}, {"btslots", "s3", 'b'},
    {"btslots", "s4", 'b'}, {"btslots", "s5", 'b'}, {"btslots", "s6", 'b'}, {"btslots", "s7", 'b'},
    {"btlock", "l0", 'i'}, {"btlock", "l1", 'i'}, {"btlock", "l2", 'i'}, {"btlock", "l3", 'i'},
    {"btroute", "r0", 'i'}, {"btroute", "r1", 'i'}, {"btroute", "r2", 'i'}, {"btroute", "r3", 'i'},
    {"btroute", "r4", 'i'}, {"btroute", "r5", 'i'}, {"btroute", "r6", 'i'}, {"btroute", "r7", 'i'},
    {"btroute", "pref", 'i'},
    {"btlock", "l4", 'i'}, {"btlock", "l5", 'i'}, {"btlock", "l6", 'i'}, {"btlock", "l7", 'i'},
    {"uisettings", "bri", 'i'}, {"uisettings", "slp", 'i'}, {"uisettings", "vol", 'i'},
    {"uisettings", "dmen", 'i'}, {"uisettings", "dmbr", 'i'},
    {"uisettings", "dmst", 'i'}, {"uisettings", "dmnd", 'i'},
    {"wifi", "ssid", 's'}, {"wifi", "pass", 's'},
    {"wifi", "ssid2", 's'}, {"wifi", "pass2", 's'}, {"wifi", "mode", 'i'},
    {"benergy", "u0", 'b'}, {"benergy", "u1", 'b'}, {"benergy", "u2", 'b'}, {"benergy", "u3", 'b'},
    {"benergy", "u4", 'b'}, {"benergy", "u5", 'b'}, {"benergy", "u6", 'b'}, {"benergy", "u7", 'b'},    // units 9-13 (added with 13 slots; records are found by name, so old backups still load)
    {"btslots", "s8", 'b'}, {"btlock", "l8", 'i'}, {"btroute", "r8", 'i'}, {"benergy", "u8", 'b'},
    {"btslots", "s9", 'b'}, {"btlock", "l9", 'i'}, {"btroute", "r9", 'i'}, {"benergy", "u9", 'b'},
    {"btslots", "s10", 'b'}, {"btlock", "l10", 'i'}, {"btroute", "r10", 'i'}, {"benergy", "u10", 'b'},
    {"btslots", "s11", 'b'}, {"btlock", "l11", 'i'}, {"btroute", "r11", 'i'}, {"benergy", "u11", 'b'},
    {"btslots", "s12", 'b'}, {"btlock", "l12", 'i'}, {"btroute", "r12", 'i'}, {"benergy", "u12", 'b'},
    {"tab", "no", 'i'},          // which Tab5 this is, of several
    {"voice", "auto", 'i'}, {"voice", "which", 'i'}, {"voice", "vol", 'i'}, {"voice", "from", 'i'}, {"voice", "to", 'i'},
    {"logsend", "nick", 's'},   // the nickname the logs are sent under
    {"uisettings", "lang", 'i'},  // screen language
    {"uisettings", "hicon", 'i'},  // text contrast
    {"uisettings", "alsth", 'i'},  // light switch: colour threshold (camera)
    {"uisettings", "alsbt", 'i'},  // light switch: screen level threshold
};
static const int N_ENTRIES = sizeof(ENTRIES) / sizeof(ENTRIES[0]);

// record on disk: [u8 nsLen][ns][u8 keyLen][key][char type][u16 len][bytes]
static void writeStr(FILE *f, const char *s) {
  uint8_t n = (uint8_t)strlen(s);
  fwrite(&n, 1, 1, f);
  fwrite(s, 1, n, f);
}

void bluetti_backup_save(void) {
  FILE *f = fopen(PATH, "wb");
  if (!f) return;
  fwrite(MAGIC, 1, sizeof(MAGIC), f);
  for (int i = 0; i < N_ENTRIES; i++) {
    const Entry &e = ENTRIES[i];
    nvs_handle_t h;
    if (nvs_open(e.ns, NVS_READONLY, &h) != ESP_OK) continue;
    uint8_t buf[256];
    uint16_t len = 0;
    bool have = false;
    if (e.type == 'b') {
      size_t sz = sizeof(buf);
      if (nvs_get_blob(h, e.key, buf, &sz) == ESP_OK) {
        len = (uint16_t)sz;
        have = true;
      }
    } else if (e.type == 's') {
      size_t sz = sizeof(buf);
      if (nvs_get_str(h, e.key, (char *)buf, &sz) == ESP_OK) {
        len = (uint16_t)sz;  // includes the NUL
        have = true;
      }
    } else if (e.type == 'i') {
      int32_t v = 0;
      if (nvs_get_i32(h, e.key, &v) == ESP_OK) {
        memcpy(buf, &v, sizeof(v));
        len = sizeof(v);
        have = true;
      }
    }
    nvs_close(h);
    if (!have) continue;
    writeStr(f, e.ns);
    writeStr(f, e.key);
    fwrite(&e.type, 1, 1, f);
    fwrite(&len, 2, 1, f);
    fwrite(buf, 1, len, f);
  }
  uint8_t zero = 0;
  fwrite(&zero, 1, 1, f);  // end marker (nsLen 0)
  fclose(f);
  ESP_LOGI(TAG, "settings backed up to SD");
}

// Is this NVS key already present (any type)? Used so restore only fills keys
// the device is missing and never overwrites a value the user has since changed.
static bool nvsKeyExists(const char *ns, const char *key) {
  nvs_handle_t h;
  if (nvs_open(ns, NVS_READONLY, &h) != ESP_OK) return false;
  size_t sz = 0;
  esp_err_t e = nvs_get_blob(h, key, nullptr, &sz);
  if (e != ESP_OK) { sz = 0; e = nvs_get_str(h, key, nullptr, &sz); }
  if (e != ESP_OK) { int32_t v; e = nvs_get_i32(h, key, &v); }
  nvs_close(h);
  return e == ESP_OK;
}

static bool readByte(FILE *f, uint8_t *b) { return fread(b, 1, 1, f) == 1; }
static int readStr(FILE *f, char *out, int max) {
  uint8_t n;
  if (!readByte(f, &n)) return -1;
  if (n >= max) return -1;
  if (n && fread(out, 1, n, f) != n) return -1;
  out[n] = 0;
  return n;
}

// force=false: fill only NVS keys the device is missing (safe, used at boot).
// force=true : overwrite every key from the backup (manual "restore" button).
// Returns the number of keys written, or -1 if no valid backup was read.
static int do_restore(bool force) {
  FILE *f = fopen(PATH, "rb");
  if (!f) return -1;
  char magic[8];
  if (fread(magic, 1, sizeof(magic), f) != sizeof(magic) || memcmp(magic, MAGIC, 6) != 0) {
    fclose(f);
    return -1;
  }
  int restored = 0, present = 0;
  while (true) {
    char ns[32], key[32];
    int nl = readStr(f, ns, sizeof(ns));
    if (nl <= 0) break;  // end marker or error
    if (readStr(f, key, sizeof(key)) < 0) break;
    uint8_t type;
    if (!readByte(f, &type)) break;
    uint16_t len = 0;
    if (fread(&len, 2, 1, f) != 1) break;
    uint8_t buf[256];
    if (len > sizeof(buf)) break;
    if (len && fread(buf, 1, len, f) != len) break;
    if (!force && nvsKeyExists(ns, key)) { present++; continue; }  // keep current value
    nvs_handle_t h;
    if (nvs_open(ns, NVS_READWRITE, &h) != ESP_OK) continue;
    if (type == 'b')
      nvs_set_blob(h, key, buf, len);
    else if (type == 's')
      nvs_set_str(h, key, (char *)buf);
    else if (type == 'i') {
      int32_t v = 0;
      memcpy(&v, buf, sizeof(v) < len ? sizeof(v) : len);
      nvs_set_i32(h, key, v);
    }
    nvs_commit(h);
    nvs_close(h);
    ESP_LOGI(TAG, "restored %s/%s from SD", ns, key);
    restored++;
  }
  fclose(f);
  ESP_LOGI(TAG, "restore(%s): %d written, %d kept", force ? "force" : "fill", restored, present);
  return restored;
}

bool bluetti_backup_restore_if_needed(void) { return do_restore(false) > 0; }
int bluetti_backup_restore_all(void) { return do_restore(true); }

void bluetti_backup_tick(void) {
  static int64_t last = 0;
  int64_t now = esp_timer_get_time();
  if (now < 20000000LL) return;                       // let slots/settings settle (~20s)
  if (last != 0 && now - last < 300000000LL) return;  // then re-save every 5 min
  last = now;
  bluetti_backup_save();  // first save ~20s after boot, so SETTINGS.BAK appears promptly
}
