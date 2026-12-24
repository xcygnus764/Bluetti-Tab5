# Stick Relay (M5Stack StickS3)

The StickS3 as a small Wi-Fi relay: iPhone hotspot -> stick -> iPad, Display Plus and others.
A trial to see how much a chip that does nothing else can pass on.

- Write it from the Tab5: SETTINGS -> CoreS3 sub unit -> STICKS3 RELAY (USB-A cable).
- Set up: join the network on the stick's screen (QR code), open http://192.168.5.1, choose the iPhone.
- Up to 3 networks, the first one preferred: lost or without internet -> the next one, and back.
  With the shared net of a Tab5 (USB dongle, Bluetooth tethering) as the second one it goes on
  when the iPhone's Wi-Fi goes to sleep.
- 2.4 GHz only: switch "Maximize Compatibility" on in the iPhone's Personal Hotspot settings.
- Button A: state / join / address. Button B: screen off. B held 5 s: forget all networks.
- Updates: the button on the stick's page (from GitHub), or from the Tab5 again.

Build: ESP-IDF 5.4, `idf.py set-target esp32s3 && idf.py build`.

## On a CoreS3 (with a Bluetooth dongle)

The same program as an independent repeater, nothing to do with the Tab5 once written:

- up to 3 Wi-Fi networks as above; when none of them has internet, the iPhone's **Bluetooth
  tethering** through a USB Bluetooth dongle on the CoreS3's own USB-C socket. The link to
  the iPhone is kept all the time (resting while the Wi-Fi works), so the change is quick.
- Power from the Base DIN's DC socket (9-24 V) or the Grove port; the battery is charged from
  it (200 mA, up to 4.1 V). The Grove port gives no 5 V out.
- Write it from the Tab5: CORES3 RELAY. Take the Grove cable and the dongle off first.
- Pair the iPhone on the screen: tap to the page "BT テザリング", "iPhone を登録する", open
  Settings > Bluetooth on the iPhone, tap the iPhone in the list, compare the number.
- Tap: next page. Held: screen off.

Build: `idf.py -B build-c3 -DCORES3=1 -DSDKCONFIG=sdkconfig.c3 "-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.cores3" build`.

## Trial: the stick as a USB network adapter on the iPhone

`main/usbnet.cpp`: on the iPhone's USB-C socket the stick is a CDC-ECM adapter and asks for an
address. If the iPhone shares its hotspot into adapters, the stick gets one and passes the net
on while no Wi-Fi network has internet; the stick's page and log tell how far it came.
Needs espressif/tinyusb as `components/tinyusb` with `scripts/tinyusb-ecm.patch`.
With this the plug is no serial port any more: to write the stick, hold its side button.

## Trial: the iPhone's USB tethering on the CoreS3

An iPhone instead of the dongle (USB-C adapter + A-to-C cable, power on the DC socket).
`main/iphone_link.h`: "Trust this computer" (usbmux and pairing: `ph_mux.h`,
certificates: `ph_cert.h`), then the net over its network interface.
`scripts/mbedtls-empty-issuer.patch` goes onto ESP-IDF's mbedtls: the pairing certificates have no names.
