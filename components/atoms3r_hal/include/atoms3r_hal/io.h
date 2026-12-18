/* SPDX-FileCopyrightText: 2026 Thomas Christoffel */
/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Relays, the button and the piezo.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    ATOMS3R_RELAY_K1, /* compressor block, NC in the C-T loop */
    ATOMS3R_RELAY_K2, /* evaporator fan */
} atoms3r_relay_t;

/* Configures both relay pins with the coils off. Call it first thing at
 * boot: a released K1 leaves the compressor to the thermostat. */
esp_err_t atoms3r_relays_init(void);
void atoms3r_relay_set(atoms3r_relay_t r, bool on);

esp_err_t atoms3r_button_init(void);
bool atoms3r_button_pressed(void);

/* The piezo on LEDC, or an active buzzer switched on and off
 * (CONFIG_FRIDGE_PIEZO_ACTIVE). 0 Hz is silence. */
esp_err_t atoms3r_piezo_init(void);
void atoms3r_piezo_tone(uint16_t hz);

#ifdef __cplusplus
}
#endif
