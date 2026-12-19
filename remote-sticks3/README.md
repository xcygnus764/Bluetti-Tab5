# Display Plus pocket remote (M5Stack StickS3)

Door LOCK / UNLOCK for the Prius from your pocket, through the Tab5 in the car.

- Power button: wake up. **A**: LOCK. **B**: UNLOCK. **Hold B 3 s**: pair.
- Switches itself off 8 s after the last press (250 mAh: months of standby).
- No Wi-Fi, no connection: one signed message is sent in Bluetooth adverts for
  2.5 s; the Tab5 picks it up. Each press uses a new number, so a recorded
  message cannot be played back to open the car.
- The key is made on the stick at random on first start. It is sent only when
  you pair, close to the Tab5, while PAIR is on (30 s).

## Pairing
1. Tab5: hold DEVICE -> PRIUS HV screen -> tap **PAIR** (30 s countdown).
2. Stick: hold **B** for 3 s. The Tab5 shows `remote: paired XXXXXXXX`.
3. Hold PAIR on the Tab5 to forget all remotes.

## Build
PlatformIO: `pio run -t upload` in this folder.

The car part works while the Tab5 holds the OBD adapter (car READY, and for
about 2 minutes after parking).
