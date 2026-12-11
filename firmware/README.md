# Firmware (prebuilt)

`bluetti-tab5-firmware.zip` — EasyLoader self-flashing Windows executable
for the M5Stack Tab5 (ESP32-P4), built from this repository (latest build).

- The archive is password-protected. The password is **not** published here;
  ask the repository owner.
- The packed image is the merged build binary (bootloader + partition table +
  app). It contains **no** NVS data, so no Wi-Fi credentials or registered BLE
  units are included — those are provisioned on-device, or restored from the
  SD `SETTINGS.BAK` backup on first boot.

## Flashing

1. Unzip and run the `.exe` on Windows.
2. Connect the Tab5 by USB-C; close any serial monitor first.
3. Follow the EasyLoader prompts (chip: esp32p4).

To keep registered units / Wi-Fi across a flash, leave an SD card with a valid
`SETTINGS.BAK` inserted — settings are restored automatically on first boot.
