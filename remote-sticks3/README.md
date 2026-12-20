# Display Plus pocket remote (M5Stack StickS3)

Door LOCK / UNLOCK for the Prius, from the stick itself - it works even when
the power station and the Tab5 are flat.

- Press **A**: LOCK, **B**: UNLOCK - straight from sleep (no power button). **Hold B 3 s**: pair.
- Deep sleep 5 s after the last press; A or B wakes it and does the door at once.
- What a press does:
  1. a signed "let go of the adapter" message in Bluetooth adverts (1.5 s) -
     a Tab5 that holds the OBD adapter releases it for 20 s,
  2. the stick connects to the OBD adapter (NEXAS NexLink) itself, sends the
     body ECU command (750 / 40: 30 11 06 80 00 lock, 30 11 06 40 00 unlock),
     resets the adapter (ATZ) and lets go,
  3. the screen shows the car's answer (OK / refused / no answer).
- My car: the first time, the stick finds the adapter by name, reads the VIN
  (car on) and asks "MY CAR?" - A: yes. From then on it uses only that
  adapter, and when the VIN answers (car on) it must match, or nothing is
  sent ("NOT MY CAR"). The VIN is kept only as a fingerprint.
  Hold **A** for 5 s to forget the car.
- Each "let go" message uses a new number signed with a key made on the stick
  at random, so nobody else can make the Tab5 let go. The key is sent only
  when you pair.

## Pairing with the Tab5 (for the "let go" message)
1. Tab5: hold DEVICE -> PRIUS HV screen -> tap **PAIR** (30 s countdown).
2. Stick: hold **B** for 3 s. The Tab5 shows `remote: paired XXXXXXXX`.
3. Hold PAIR on the Tab5 to forget all remotes.
Without a Tab5 (or unpaired) the stick still works when the adapter is free.

## Build
PlatformIO: `pio run -t upload` in this folder.

Still to try: whether the body ECU takes the command with the car switched
off and parked.
