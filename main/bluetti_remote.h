// Pocket remote (M5Stack StickS3) for the Tab5, over Bluetooth LE adverts.
//
// The stick does not connect: on a button press it sends one signed message
// in its adverts for about 2.5 s, and the Tab5 (which scans all the time for
// the BLUETTI units) picks it up.
//
//   manufacturer data (AD 0xFF): FF FF 'D' 'P' 'R' ver type ...
//   type 1, command: id[4] counter[4, LE] cmd[1] mac[8]
//       mac = first 8 bytes of HMAC-SHA256(key, id | counter | cmd)
//       accepted only with a counter above the last one seen (no replays)
//   type 2, pairing: id[4] key[16]
//       accepted only while pairing is switched on on the Tab5 screen (30 s)
//
// The key is made on the stick (random) and only travels in the pairing
// advert. Nothing secret is in the source of either side.
#pragma once
#include <stdbool.h>
#include <stdint.h>

struct ble_gap_disc_desc;

#define BLUETTI_REMOTE_LOCK 1
#define BLUETTI_REMOTE_UNLOCK 2
// The stick does the door itself (works with the Tab5 flat too): these only
// tell the Tab5 to let go of the OBD adapter for 20 s.
#define BLUETTI_REMOTE_STICK_LOCK 3
#define BLUETTI_REMOTE_STICK_UNLOCK 4
// 10.. reserved for the BLUETTI units (AC / DC switch) later

void bluetti_remote_start(void);  // load the paired remotes (NVS)
// Every advert the Tab5 hears. True if it was one of ours (not a BLUETTI).
bool bluetti_remote_on_adv(const struct ble_gap_disc_desc *d);

void bluetti_remote_pair_start(void);   // accept a pairing advert for 30 s
int bluetti_remote_pair_left(void);     // seconds of pairing left, 0 = off
int bluetti_remote_count(void);         // paired remotes
void bluetti_remote_forget_all(void);
// The last thing a remote did, for the screen: text and its age in seconds
// (-1 = nothing yet).
int bluetti_remote_last(char *out, int n);
