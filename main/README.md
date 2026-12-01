ESP32-C5 standalone messenger

Radio TX GPIO26; radio RX GPIO8 by default. If your receiver DATA is on GPIO9, change #define RADIO_RX_GPIO 8 to 9 in main/messenger.c. Do not connect two receiver DATA lines together.

Portrait display: 240x320. Original hardware SPI LCD and touch pin assignments preserved.

RMT RX signal_range_min_ns is 0 because ESP32-C5 rejects the original 100000 ns hardware filter value; decoder retains pulse-length validation.

Build with ESP-IDF project using main/CMakeLists.txt. Untested on physical hardware.
