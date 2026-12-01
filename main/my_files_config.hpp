#pragma once

#include "driver/gpio.h"
#include "driver/spi_master.h"

#define MY_FILES_SD_ROOT "/sdcard"

#define MY_FILES_SD_HOST SPI2_HOST

#define MY_FILES_SD_SCLK 6
#define MY_FILES_SD_MOSI 7
#define MY_FILES_SD_MISO 2
#define MY_FILES_SD_CS 10

#define MY_FILES_SD_FREQ_KHZ 4000