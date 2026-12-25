# Display Plus unit remote (M5Stack StickS3)

The BLUETTI units of a Tab5 on a StickS3 that is always on USB power: values, AC / DC,
the iPhone's hotspot, alerts, and the external light. Bluetooth only, no Wi-Fi.

- **A (big)**: press = choose, hold = do it. **B (side)**: press = next page, hold = units <-> functions.
- Link: Tab5 SETTINGS > LINK TAB5s / STICKS3 > LINK A TAB5, then hold A on the stick; compare the number, YES on the Tab5.
- Link it anew: hold A and B for 3 s, then hold A.
- External light: a Grove MOSFET on the stick's Grove port follows the Tab5's light level (G9 and G10 carry the same signal).
- Alerts: 20 %, 10 %, full, a unit gone for a minute. No sound from 22:00 to 7:00.

Build: `pio run` in this folder. Logic test: `scripts/test_stick.cpp`.
