#!/usr/bin/env python3
"""Three changes to espressif/esp_hosted (host side) that the shared net needs.
Usage: patch_hosted.py <project>/managed_components/espressif__esp_hosted
Safe to run again. The C6 firmware is not touched.

1. RX: when the task that copies the last chunk was not done, the chunk just read
   (up to ~20 packets) was thrown away. Now the reader waits for it.
2. TX: waiting for free buffers on the C6 slept with the SDIO bus locked, so nothing
   could be received meanwhile. Now the bus is free while it waits.
3. TX of the station side: dropped while the C6 said "slow down". Now it queues, as
   the access point side always did.
"""
import sys, pathlib
root = pathlib.Path(sys.argv[1])
def patch(rel, pairs):
    f = root / rel
    s = f.read_text()
    for a, b in pairs:
        if b in s: continue
        if s.count(a) != 1: sys.exit(f"{rel}: text not found once - another version of esp_hosted?\n{a}")
        s = s.replace(a, b)
    f.write_text(s)
patch("host/drivers/transport/sdio/sdio_drv.c", [
("""		if (double_buf.read_index < 0) {
			double_buf.read_index = double_buf.write_index;""",
"""		/* Display Plus 1: wait for the copy task instead of dropping this chunk */
		if (double_buf.read_index >= 0)
			hosted_rx_waits = hosted_rx_waits + 1;
		for (int w = 0; double_buf.read_index >= 0 && w < 2000; w++)
			g_h.funcs->_h_usleep(w < 5 ? 100 : 1000);

		if (double_buf.read_index < 0) {
			double_buf.read_index = double_buf.write_index;"""),
("""				g_h.funcs->_h_usleep(interval_us);
				if (interval_us < MAX_BUFF_FETCH_PERIODICITY) {
					interval_us += 400;
				}
				continue;""",
"""				/* Display Plus 2: the bus is free for receiving while we wait */
				hosted_tx_waits = hosted_tx_waits + 1;
				SDIO_DRV_UNLOCK();
				g_h.funcs->_h_usleep(interval_us);
				SDIO_DRV_LOCK();
				interval_us = retry > MAX_WRITE_BUF_RETRIES - 5 ? 150 : 1000;
				continue;"""),
("#define MAX_BUFF_FETCH_PERIODICITY 30000\n", "#define MAX_BUFF_FETCH_PERIODICITY 30000\n/* Display Plus: how often patch 1 and 2 had to wait, for the speed test's log line */\nextern volatile unsigned int hosted_rx_waits, hosted_tx_waits;\n"),
("static const char TAG[] = \"H_SDIO_DRV\";\n", "static const char TAG[] = \"H_SDIO_DRV\";\nvolatile unsigned int hosted_rx_waits, hosted_tx_waits;\n"),
("	uint32_t interval_us = 400;\n", "	uint32_t interval_us = 150;\n"),
("#define MAX_WRITE_BUF_RETRIES             50\n", "#define MAX_WRITE_BUF_RETRIES             250\n"),
])
patch("host/drivers/transport/transport_drv.c", [
("	if (unlikely(wifi_tx_throttling)) {\n", "	if (0 /* Display Plus 3: queued, not dropped */ && wifi_tx_throttling) {\n"),
])
print("esp_hosted patched")
