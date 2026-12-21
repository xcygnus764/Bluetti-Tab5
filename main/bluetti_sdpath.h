// Where each kind of file lives on the SD card.
//   DATA/    other CSV logs; the 1-minute records by year and month:
//            DATA/YYYY/MM/YYYYMMDD.CSV
//   LOGS/    restart / operation history, frame logs, register surveys, OBD log, heap log
//   SCREEN/  screenshots (SCRnnn.BMP)
//   (root)   the settings backup, and anything else
// Names stay 8.3 (FATFS long names are off). Files from the old flat layout
// are moved into their folder once, at boot (bluetti_sd_migrate).
#pragma once
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <dirent.h>
#include <strings.h>
#include <sys/stat.h>

#define SD_ROOT "/sdcard"
#define SD_DATA "/sdcard/DATA"
#define SD_LOGS "/sdcard/LOGS"
#define SD_SHOTS "/sdcard/SCREEN"

static inline bool sd_ends(const char *n, const char *ext) {
  size_t L = strlen(n), E = strlen(ext);
  return L > E && strcasecmp(n + L - E, ext) == 0;
}
// The folder a file of this name belongs in.
static inline const char *sd_dir_for(const char *n) {
  if (sd_ends(n, ".bmp") && strncasecmp(n, "scr", 3) == 0) return SD_SHOTS;
  if (strcasecmp(n, "heaplog.csv") == 0) return SD_LOGS;  // a diagnostic, not a record
  if (sd_ends(n, ".csv")) return SD_DATA;
  if (sd_ends(n, ".txt") &&
      (strcasecmp(n, "boot.txt") == 0 || strcasecmp(n, "events.txt") == 0 || strncasecmp(n, "flog", 4) == 0 ||
       strncasecmp(n, "regdump", 7) == 0 || strncasecmp(n, "obdlog", 6) == 0))
    return SD_LOGS;
  return SD_ROOT;
}
// A day's 1-minute record: YYYYMMDD.CSV
static inline bool sd_is_day(const char *n) {
  if (strlen(n) != 12 || !sd_ends(n, ".csv")) return false;
  for (int i = 0; i < 8; i++)
    if (n[i] < '0' || n[i] > '9') return false;
  return true;
}
// Full path for a file name (no folder in the name).
static inline void sd_path(char *out, size_t n, const char *name) {
  if (sd_is_day(name)) snprintf(out, n, SD_DATA "/%.4s/%.2s/%s", name, name + 4, name);
  else snprintf(out, n, "%s/%s", sd_dir_for(name), name);
}
// Make DATA/YYYY/MM for a day's record (cheap when they exist).
static inline void sd_day_dirs(const char *name) {
  char d[48];
  snprintf(d, sizeof(d), SD_DATA "/%.4s", name);
  mkdir(d, 0775);
  snprintf(d, sizeof(d), SD_DATA "/%.4s/%.2s", name, name + 4);
  mkdir(d, 0775);
}
// Every day's record on the card: names (YYYYMMDD.CSV), any order.
static inline std::vector<std::string> sd_day_files() {
  std::vector<std::string> out;
  DIR *dy = opendir(SD_DATA);
  if (!dy) return out;
  std::vector<std::string> years;
  while (struct dirent *e = readdir(dy))
    if (e->d_type == DT_DIR && strlen(e->d_name) == 4) years.push_back(e->d_name);
  closedir(dy);
  for (const std::string &y : years)
    for (int m = 1; m <= 12; m++) {
      char d[48];
      snprintf(d, sizeof(d), SD_DATA "/%s/%02d", y.c_str(), m);
      if (DIR *dm = opendir(d)) {
        while (struct dirent *e = readdir(dm))
          if (sd_is_day(e->d_name)) out.push_back(e->d_name);
        closedir(dm);
      }
    }
  return out;
}

// Make the folders and move old-layout files from the root into them. A file
// already in the folder (an older firmware wrote to the root again) gets the
// root copy appended for text / CSV; a screenshot gets the next free number.
static inline void bluetti_sd_migrate() {
  mkdir(SD_DATA, 0775);
  mkdir(SD_LOGS, 0775);
  mkdir(SD_SHOTS, 0775);
  std::vector<std::string> names;
  if (DIR *d = opendir(SD_ROOT)) {
    while (struct dirent *e = readdir(d))
      if (e->d_type != DT_DIR && strcmp(sd_dir_for(e->d_name), SD_ROOT) != 0) names.push_back(e->d_name);
    closedir(d);
  }
  {  // the first folder version put HEAPLOG.CSV in DATA
    struct stat st;
    if (stat(SD_DATA "/HEAPLOG.CSV", &st) == 0 && stat(SD_LOGS "/HEAPLOG.CSV", &st) != 0)
      rename(SD_DATA "/HEAPLOG.CSV", SD_LOGS "/HEAPLOG.CSV");
  }
  for (const std::string &nm : names) {
    char src[300], dst[300];
    snprintf(src, sizeof(src), SD_ROOT "/%s", nm.c_str());
    if (sd_is_day(nm.c_str())) sd_day_dirs(nm.c_str());
    sd_path(dst, sizeof(dst), nm.c_str());
    struct stat st;
    if (stat(dst, &st) != 0) {
      rename(src, dst);
      continue;
    }
    if (sd_ends(nm.c_str(), ".bmp")) {
      for (int k = 1; k < 1000; k++) {
        snprintf(dst, sizeof(dst), SD_SHOTS "/SCR%03d.BMP", k);
        if (stat(dst, &st) != 0) { rename(src, dst); break; }
      }
      continue;
    }
    FILE *in = fopen(src, "rb"), *out = in ? fopen(dst, "ab") : nullptr;
    if (in && out) {
      char buf[1024];
      size_t r;
      while ((r = fread(buf, 1, sizeof(buf), in)) > 0) fwrite(buf, 1, r, out);
    }
    if (out) fclose(out);
    if (in) fclose(in);
    if (in && out) remove(src);
  }
}
