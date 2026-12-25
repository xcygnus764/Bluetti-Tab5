# Display Plus external light (M5Stack StickS3)

Moves the Tab5's external light (Seeed Grove - MOSFET) to a StickS3, so that no cable goes to
the Tab5. The stick follows LIGHT on the Tab5 (screen, voice, browser) over Bluetooth, without
any Wi-Fi. It stays on USB power.

- **A** (big): click brighter, hold on / off. **B** (side): click darker, hold screen brightness.
  Both 3 s: link with another Tab5. The buttons work without the Tab5 too.
- The link away (Tab5 restarts, out of reach): the light stays as it is.
- After a start the light stays off until the Tab5 is reached or a button is pressed.
- "電源が弱く再起動しました": the lamp pulled the voltage down. The light then stays off until
  another brightness is asked for. Give the lamp its own 5 V at the MOSFET's screw terminals,
  or put a large capacitor there.
- The screen goes dark a minute after the last press.

Wiring: Grove cable from the stick's Grove port to the MOSFET. The signal is put on both G9 and
G10, so the order of the two wires does not matter; 5 V on the port is switched on by the program.

## Install
Tab5: SETTINGS > write program > STICKS3 LIGHT. Then SETTINGS > LINK TAB5s / STICKS3 >
LINK A TAB5, and hold the stick's big button.

`src/light_logic.h` is tested by `scripts/test_light.cpp`.
