/* What the C6 was busy with while the net was passed on. Shared by the Tab5 and
 * the C6 firmware (c6b/slave/main), asked over esp-hosted's custom messages. */
#pragma once
#include <stdint.h>
#define C6STAT_ASK 0x44500001u    /* Tab5 -> C6, 1 byte: 1 = start over, 2 = tell */
#define C6STAT_ANSWER 0x44500002u /* C6 -> Tab5, a c6stat_t */
#define C6STAT_VER 1
typedef struct {
	uint32_t ver, ms;                 /* since "start over" */
	uint32_t ap_pk, sta_pk, bytes_kb; /* handed to the Wi-Fi: to our devices, to the phone */
	uint32_t up_pk;                   /* handed to the Tab5 */
	uint32_t wait_ms, waited, dropped; /* no free send buffer: how long, how many packets, given up */
	uint32_t idle, wifi, recv, send, sdio, other; /* the one core, 1000 = all of the time */
	uint32_t ppdu, mpdu, retry, ack, ba, ba_bits, rtt_ms; /* over the air (best effort), as the driver counts */
	uint32_t fail_cts, fail_ack;
	int32_t ap_rssi, sta_rssi;
	uint32_t ap_phy, sta_phy;         /* bits: 1 b, 2 g, 4 n, 8 ax */
	uint32_t ap_bw, sta_bw;           /* 20 / 40 */
	uint32_t free_b, min_b, large_b;  /* RAM */
	uint32_t tx_type, tx_num, rx_num, ba_win; /* Wi-Fi buffers: 0 fixed / 1 as needed, how many */
} c6stat_t;
