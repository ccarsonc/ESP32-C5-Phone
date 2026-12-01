# ESP32-C5 Phone

A standalone handheld device firmware project for the ESP32-C5, built with ESP-IDF and LVGL. The project explores a touchscreen phone-style interface, local applications, wireless connectivity, and text messaging.

## Features

- 240 × 320 touchscreen interface
- Home screen and application navigation
- Text messaging over 433 MHz ASK/OOK radio
- Contact management and device discovery
- Wi-Fi scanning, connection management, and saved networks
- Display brightness and touch calibration settings
- Lock screen with swipe-to-unlock interaction
- Calculator, calendar, and file browser applications

Features are under active development; availability and stability may vary by firmware revision. This project does not imply cellular voice or SMS support.

## Hardware

| Component | Specification |
| --- | --- |
| Microcontroller | ESP32-C5 |
| Flash | 16 MB on the development hardware |
| Display | ILI9341, 240 × 320, SPI |
| Touch controller | XPT2046 |
| Radio | External 433 MHz ASK/OOK transmitter and receiver |

Verify wiring, voltage levels, GPIO assignments, and flash configuration against the current source and your hardware before flashing.

## Build requirements

- ESP-IDF v5.5.1
- ESP32-C5 toolchain
- USB data cable and compatible development hardware

## Build on macOS

Activate your ESP-IDF environment (adjust the path if necessary):

```sh
source ~/esp/v5.5.1/esp-idf/export.sh
```

From the project root:

```sh
idf.py set-target esp32c5
idf.py build
```

If the project already has an ESP32-C5 configuration, use `idf.py build` directly to avoid resetting existing configuration settings.

## Flash and monitor

```sh
idf.py -p /dev/cu.YOUR_DEVICE flash monitor
```

Replace `/dev/cu.YOUR_DEVICE` with the correct serial port. Press Ctrl+] to exit the serial monitor.

## Development status

This firmware is experimental and under active development. Hardware integration, radio reliability, application functionality, and storage support may change between revisions.
