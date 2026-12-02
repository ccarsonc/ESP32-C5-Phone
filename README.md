# ESP32-C5 Phone

A standalone handheld firmware project for the ESP32-C5, built with ESP-IDF and LVGL. Inspired by ESP-Brookesia, the project provides a touchscreen phone-style interface, local applications, wireless connectivity, and offline text messaging over 433 MHz ASK/OOK radio.

## Features

- 240 × 320 touchscreen interface
- Home screen and application navigation
- Text messaging over 433 MHz ASK/OOK radio without Wi-Fi or internet access
- Contact management and device discovery
- Wi-Fi scanning, connection management, and saved networks
- Display brightness and touch calibration settings
- Lock screen with swipe-to-unlock interaction
- Calculator, calendar, and file browser applications
- Optional external physical home button (supported firmware revisions)

Features are under active development. This project does not provide cellular voice or SMS support.

## Hardware

### RockBase IoT NM-CYD-C5

The reference development board is the RockBase IoT NM-CYD-C5 (ESP32-C5 Cheap Yellow Display).

<p align="center">
  <img src="https://wiki.rockbaseiot.com/assets/images/nm-cyd-c5-color-f85f593b30bf80435683d9de86685e6f.png" alt="RockBase IoT NM-CYD-C5 front view" width="420">
</p>

*Official manufacturer photograph showing an example of the board, not this project's firmware.*

| Component | Specification |
| --- | --- |
| Development board | RockBase IoT NM-CYD-C5 |
| Microcontroller | ESP32-C5 |
| Flash | 16 MB |
| PSRAM | 8 MB |
| Display | 2.8-inch TFT, 240 × 320, SPI |
| LCD driver | ILI9341 used by this firmware; vendor also documents ST7789 variants |
| Touch controller | XPT2046 resistive touch |
| Wi-Fi | Dual-band 2.4 GHz / 5 GHz Wi-Fi 6 |
| Bluetooth | Bluetooth LE |
| Storage | microSD card slot |
| Radio | External 433 MHz ASK/OOK transmitter and receiver |

### Board pinout

<p align="center">
  <img src="https://wiki.rockbaseiot.com/assets/images/nm-cyd-c5-pinout-0a06ae7fdaedc9d12729a4ab75bcd7bb.jpg" alt="RockBase IoT NM-CYD-C5 rear connector pinout" width="850">
</p>

Images credited to RockBase IoT and hosted on the manufacturer's wiki.

- [Official board documentation](https://wiki.rockbaseiot.com/docs/products/nm-cyd-c5/)
- [Manufacturer hardware repository](https://github.com/RockBase-iot/NM-CYD-C5)

## 433 MHz radio wiring

The messenger uses separate ASK/OOK transmitter and receiver modules. Select modules compatible with 433 MHz and 3.3 V ESP32 logic. SPI-based radios such as the CC1101 and LoRa modules are not direct replacements for the current driver.

### Required components

- One 433 MHz ASK/OOK transmitter module
- One 433 MHz ASK/OOK receiver module
- Jumper wires or suitable connector cables
- Suitable 433 MHz antennas
- Level shifting or a voltage divider if required by the receiver

### Transmitter (TX)

| Transmitter pin | NM-CYD-C5 connection |
| --- | --- |
| DATA / IN | GPIO26 (P1 pin 3) |
| VCC | Module-rated supply (3.3 V or 5 V, as specified by its manufacturer) |
| GND | Common GND |
| ANT | Suitable 433 MHz antenna |

### Receiver (RX)

| Receiver pin | NM-CYD-C5 connection |
| --- | --- |
| DATA / OUT | GPIO8 (P1 pin 2) |
| VCC | Module-rated supply (3.3 V or 5 V, as specified by its manufacturer) |
| GND | Common GND |
| ANT | Suitable 433 MHz antenna |

If the receiver has two DATA pins, consult its pinout to determine whether they are equivalent.

### Wiring overview

```text
NM-CYD-C5                 433 MHz TX module
GPIO26 (P1-3) ----------> DATA
Rated supply -----------> VCC
GND --------------------> GND

NM-CYD-C5                 433 MHz RX module
GPIO8  (P1-2) <---------- DATA (3.3 V logic only)
Rated supply -----------> VCC
GND --------------------> GND
```

The P1 extension header exposes IO4, IO8, IO26 and GND. The CN1 connector exposes 3.3 V, IO9, IO8 and GND. Confirm connector orientation using the board pinout; P1 itself does not provide a power pin.

### Voltage and GPIO precautions

- Disconnect USB and any external power before wiring.
- Never connect a 5 V data output directly to an ESP32-C5 GPIO. Use appropriate level shifting if the receiver output exceeds 3.3 V.
- Power each module from a suitable regulated supply, not from a GPIO output. All grounds must be connected together.
- Verify that the transmitter accepts a 3.3 V logic-high signal when powered at its rated voltage.
- GPIO8 has an onboard pull-up and is shared with the I2C connector. Do not use I2C on this pin while it is assigned to radio reception.
- GPIO26 is also connected to the onboard speaker amplifier input and is an ESP32-C5 strapping pin. Avoid simultaneous audio use and ensure the transmitter does not force an incorrect boot level. If necessary, relocate the radio signal to an unused exposed GPIO and update the firmware.
- A straight quarter-wave wire antenna is approximately 17.3 cm at 433 MHz; use the module's designated antenna connection and follow its antenna recommendations.
- Observe applicable local radio regulations, including frequency, power, antenna and transmission restrictions.

### Firmware configuration

The published radio pin definitions are in [`main/messenger.cpp`](main/messenger.cpp):

```cpp
#define RADIO_TX_GPIO 26
#define RADIO_RX_GPIO 8
```

If different GPIOs are used, change these definitions and rebuild the firmware.

### Testing messaging

1. Connect the transmitter and receiver to each compatible device.
2. Build and flash the firmware.
3. Enable the 433 MHz radio in the device settings or quick controls, where available.
4. Open Messenger and ensure each device has a unique device ID.
5. Use device discovery and pairing to add a nearby compatible device.
6. Send a short test message and verify reception on the other device.
7. Monitor serial logs if discovery or message delivery fails.

Pairing is not encryption or authentication. Radio messages should not be considered private, and delivery is not guaranteed. Do not rely on this experimental firmware as your sole emergency communications system.

## Optional physical home button

An external momentary push button can be used to return to the home screen on firmware revisions that include Home Button settings.

### Recommended wiring

Use GPIO4 on the P1 extension connector, provided it is not already assigned to another peripheral (including LP-UART/GPS).

| Push button terminal | NM-CYD-C5 connection |
| --- | --- |
| Switch terminal 1 | GPIO4 (P1 pin 1) |
| Switch terminal 2 | GND (P1 pin 4) |

```text
GPIO4 ----[ Normally open push button ]---- GND
```

This wiring assumes an active-low input with an internal pull-up: released = HIGH, pressed = LOW. If your firmware uses another polarity, adjust its configuration or source accordingly. No separate power wire is required for a basic mechanical switch.

### Configure the home button

1. Open Settings and select Home Button.
2. Enable the home button feature.
3. Set the GPIO to 4.
4. Verify that the on-screen test indicator changes when the button is pressed.
5. Save the configuration to NVS (using Save if shown).
6. Leave the configuration screen and press the button to return home.

**Important:** Some firmware revisions may default to GPIO6. Do not use GPIO6 for the home button on this board: it is the shared SPI clock for the display, touch controller and SD card. GPIO9 is another potential alternative if the I2C bus is unused. Do not use GPIO8 or GPIO26 while the radio is connected, or GPIO28 if the onboard BOOT button is used for locking and unlocking.

The external home button is optional and is separate from the onboard BOOT and RESET buttons. For illuminated switches, wire the LED independently using its rated supply and current limiting; do not feed LED supply voltage into the GPIO.

## Build requirements

- ESP-IDF v5.5.1
- ESP32-C5 toolchain
- USB data cable and compatible development hardware
- Optional external 433 MHz radio modules and home button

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

Replace `/dev/cu.YOUR_DEVICE` with the correct serial port. To list macOS serial devices:

```sh
ls /dev/cu.*
```

Press Ctrl+] to exit the serial monitor.

## Development status

This firmware is experimental and under active development. Hardware integration, radio reliability, application functionality, and storage support may change between revisions. Verify your board revision, GPIO assignments, module voltage levels and flash configuration before building or flashing.
