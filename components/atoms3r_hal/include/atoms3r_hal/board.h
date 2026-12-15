/* SPDX-FileCopyrightText: 2026 Thomas Christoffel */
/* SPDX-License-Identifier: Apache-2.0 */
/*
 * M5Stack AtomS3R (ESP32-S3-PICO-1-N8R8: 8 MB flash, 8 MB octal PSRAM).
 * Internal pins from M5GFX's board data for the AtomS3R and M5Stack's pin
 * map; the external ones come from Kconfig.
 */
#pragma once

#include "sdkconfig.h"

/* Reported as hardware.board and matched by the registry's reportedAs.
 * Never change it: OTA updates match on it. */
#define ATOMS3R_BOARD_NAME "M5Stack AtomS3R"

/* 0.85" 128x128 panel on SPI. */
#define ATOMS3R_PIN_LCD_SCLK 15
#define ATOMS3R_PIN_LCD_MOSI 21
#define ATOMS3R_PIN_LCD_DC 42
#define ATOMS3R_PIN_LCD_CS 14
#define ATOMS3R_PIN_LCD_RST 48
#define ATOMS3R_LCD_W 128
#define ATOMS3R_LCD_H 128

/* Internal I2C: the LP5562 LED driver whose W channel is the backlight
 * (and the BMI270/BMM150, unused here). */
#define ATOMS3R_PIN_I2C_SDA 45
#define ATOMS3R_PIN_I2C_SCL 0
#define ATOMS3R_LP5562_ADDR 0x30

/* The button under the display, low when pressed. */
#define ATOMS3R_PIN_BUTTON 41

#define ATOMS3R_PIN_K1 CONFIG_FRIDGE_PIN_K1
#define ATOMS3R_PIN_K2 CONFIG_FRIDGE_PIN_K2
#define ATOMS3R_PIN_ONEWIRE CONFIG_FRIDGE_PIN_ONEWIRE
#define ATOMS3R_PIN_PIEZO CONFIG_FRIDGE_PIN_PIEZO
