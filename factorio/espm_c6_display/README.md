# ESP32-C6 research ESPM display

Firmware and host feeder for the Waveshare ESP32-C6-Touch-LCD-1.47.

## Hardware

- 1.47-inch IPS LCD, 172 x 320 pixels, JD9853 controller
- ESP32-C6FH8, 8 MB flash, native USB serial/JTAG
- Display SPI: SCK GPIO1, MOSI GPIO2, CS GPIO14, DC GPIO15, reset GPIO22
- Backlight: GPIO23
- QMI8658A IMU: I2C SDA GPIO18, SCL GPIO19, address 0x6B

The firmware uses the accelerometer to rotate the panel into the nearest upright orientation. It intentionally shows one space-grouped integer, not a dashboard: the current research effective science-per-minute value. It turns amber when the USB feed stops for more than four seconds.

## Data path

`oblivion-science-signal` already writes one live sample per second to `/run/user/$UID/oblivion-science.json`. Its `rate` field is the effective research rate measured from research-progress deltas. `feed.py` copies that number to the display over USB serial once per second.

## Build and flash

The build uses the installed `m5stack:esp32` 3.3.10 Arduino core with the M5NanoC6 ESP32-C6 target and Waveshare's bundled display library. `flash.sh` automatically caches the upstream Waveshare support repo at commit `643e6d1a0673190658bfc149c97ff8218daf2973`; the registry copy of Arduino_GFX 1.5.9 is not compatible with this core.

Connect the ESP32-C6-Touch-LCD-1.47 in download mode, find its persistent `/dev/serial/by-id/...` path, then run:

```sh
cd /home/jc/Projects/personal/oblivion-theme/factorio/espm_c6_display
./flash.sh /dev/serial/by-id/usb-Espressif_USB_JTAG_serial_debug_unit_<serial>-if00
```

`flash.sh` probes the chip before upload and refuses to flash unless esptool reports `ESP32-C6`; this protects the similarly enumerating ESP32-P4/Tab5.

## Live feeder service

After flashing, install the user service with the same persistent by-id path:

```sh
./install-service.sh /dev/serial/by-id/usb-Espressif_USB_JTAG_serial_debug_unit_<serial>-if00
systemctl --user status oblivion-espm-c6.service
```

The service is deliberately keyed to the board's unique by-id path rather than `/dev/ttyACM0`, because the Tab5 exposes the same Espressif USB product class.
