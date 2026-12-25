// Between two Tab5s: who connects, who speaks to Siri, which numbers they carry.
// Pure logic, run on a PC by scripts/test_peer.cpp.
#pragma once
#include <stdint.h>
#include <stdio.h>
#include <string.h>
// One Bluetooth link serves both directions: the one with the higher id calls, the other advertises.
static inline bool peer_calls(const char *me, const char *other) { return strcmp(me, other) > 0; }
// Of all linked Tab5s that could call Siri only one does: the lowest number, then the lowest id.
static inline bool peer_before(int noA, const char *idA, int noB, const char *idB) { return noA != noB ? noA < noB : strcmp(idA, idB) < 0; }
// Two with the same number: the one with the higher id takes the lowest free one. 0 = stays.
static inline int peer_renumber(int me, const char *myId, const int *no, const char *const *id, int n) {
  bool clash = false;
  unsigned used = 0;
  for (int k = 0; k < n; k++) {
    if (no[k] >= 1 && no[k] <= 4) used |= 1u << no[k];
    if (no[k] == me && strcmp(myId, id[k]) > 0) clash = true;
  }
  if (!clash) return 0;
  for (int v = 1; v <= 4; v++) if (!(used >> v & 1)) return v;
  return 0;
}
// "Q <seq> <mac> <path>" -> its parts; false: not one
static inline bool peer_parse(char *q, unsigned long *seq, char **mac, char **path) {
  if (q[0] != 'Q' || q[1] != ' ') return false;
  char *a = strchr(q + 2, ' ');
  if (!a) return false;
  char *b = strchr(a + 1, ' ');
  if (!b || b - a != 17 || b[1] != '/') return false;
  *a = *b = 0;
  if (sscanf(q + 2, "%lu", seq) != 1) return false;
  *mac = a + 1;
  *path = b + 1;
  return true;
}
static inline int peer_arg(const char *path, const char *key, int def) {
  const char *p = strchr(path, '?');
  const size_t l = strlen(key);
  while (p) {
    p++;
    if (!strncmp(p, key, l) && p[l] == '=') { int v = def; sscanf(p + l + 1, "%d", &v); return v; }
    p = strchr(p, '&');
  }
  return def;
}
