// CoreS3 sub unit on the USB-A jack: carries extra BLE links for the Tab5.
// This module only moves frames (relay_proto.h); bluetti_ble.cpp treats a unit
// behind the CoreS3 like one of its own links.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef void (*relay_frame_cb)(uint8_t type, uint8_t ch, const uint8_t *data, size_t len);
typedef void (*relay_state_cb)(bool up);  // called from the relay task

void bluetti_relay_start(relay_frame_cb on_frame, relay_state_cb on_state);
bool bluetti_relay_up(void);         // sub unit answered and is usable
bool bluetti_relay_mismatch(void);   // it answered, but with another protocol version
int bluetti_relay_max_links(void);   // 0 while not up
int bluetti_relay_status(char *buf, int n);  // why it is not up (text; buf may be NULL)
// Write firmware to the device on the USB-A port (blocks, takes about half a
// minute). img: complete image for address 0, must stay valid until it returns.
// keep_from..keep_to: flash that is left as it is (settings), 0,0 = write it all.
// on_stage(romflash::ST_*, percent). False: err holds a short English reason.
bool bluetti_relay_flash(const uint8_t *img, size_t len, size_t keep_from, size_t keep_to,
                         void (*on_stage)(int st, int pct), char *err, size_t errn);
// The USB Bluetooth dongle (bluetti_dongle.cpp) can take the CoreS3's place: it
// speaks the same frames. False: a CoreS3 is there, the dongle is not used.
typedef bool (*relay_alt_send)(uint8_t type, uint8_t ch, const uint8_t *data, size_t len);
bool bluetti_relay_alt(relay_alt_send send, int max);  // NULL = gone
void bluetti_relay_alt_max(int max);
void bluetti_relay_alt_frame(uint8_t type, uint8_t ch, const uint8_t *data, size_t len);
bool bluetti_relay_is_dongle(void);
bool bluetti_relay_send(uint8_t type, uint8_t ch, const uint8_t *data, size_t len);
