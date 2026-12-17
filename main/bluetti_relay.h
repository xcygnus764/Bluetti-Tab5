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
bool bluetti_relay_send(uint8_t type, uint8_t ch, const uint8_t *data, size_t len);
