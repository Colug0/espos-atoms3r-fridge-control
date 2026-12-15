/* SPDX-FileCopyrightText: 2026 Thomas Christoffel */
/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The AtomS3R's 128x128 panel (GC9107 or ST7735S, Kconfig) over raw
 * esp_lcd panel IO, and its backlight on the LP5562's W channel.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Called from the SPI interrupt when a flush has gone out. */
typedef void (*atoms3r_flush_done_cb_t)(void *ctx);

esp_err_t atoms3r_display_init(atoms3r_flush_done_cb_t done_cb, void *ctx);

/* Sends a w x h block of RGB565 pixels, big-endian (the panel's order), to
 * (x, y). Returns at once; done_cb runs when the DMA finished. */
void atoms3r_display_flush(int x, int y, int w, int h, const void *pixels);

/* 0 = dark, 255 = full. Fails when the LP5562 does not answer. */
esp_err_t atoms3r_backlight_set(uint8_t level);

#ifdef __cplusplus
}
#endif
