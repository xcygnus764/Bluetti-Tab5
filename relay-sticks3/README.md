# Stick Relay (M5Stack StickS3)

The StickS3 as a small Wi-Fi relay: iPhone hotspot -> stick -> iPad, Display Plus and others.
A trial to see how much a chip that does nothing else can pass on.

- Write it from the Tab5: SETTINGS -> CoreS3 sub unit -> STICKS3 RELAY (USB-A cable).
- Set up: join the network on the stick's screen (QR code), open http://192.168.5.1, choose the iPhone.
- 2.4 GHz only: switch "Maximize Compatibility" on in the iPhone's Personal Hotspot settings.
- Button A: state / join / address. Button B: screen off. B held 5 s: forget the iPhone.
- Updates: the button on the stick's page (from GitHub), or from the Tab5 again.

Build: ESP-IDF 5.4, `idf.py set-target esp32s3 && idf.py build`.
