/* SPDX-FileCopyrightText: 2026 Thomas Christoffel */
/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The evaporator fan (relay K2). Pure logic, tested on the host.
 *
 * The device does not measure the compressor current, so "the compressor
 * runs" is what the controller knows: in the local stage, K1 released means
 * the thermostat (set colder than the setpoint) lets it run. In the
 * thermostat stage the device does not know it, and every mode that follows
 * the compressor falls back to the evaporator rule.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    FRIDGE_FAN_AUTO,      /* while the compressor runs */
    FRIDGE_FAN_OFF,
    FRIDGE_FAN_ON,
    FRIDGE_FAN_START,     /* for time_s from each compressor start */
    FRIDGE_FAN_DELAY,     /* from time_s after a start until the stop */
    FRIDGE_FAN_AFTERRUN,  /* while it runs and time_s after the stop */
    FRIDGE_FAN_AFTERONLY, /* only for time_s after each stop */
    FRIDGE_FAN_EVAP,      /* while the evaporator is evap_delta_k colder than the box */
} fridge_fan_mode_t;

typedef struct {
    fridge_fan_mode_t mode;
    uint32_t time_s;     /* x of the timed modes */
    float evap_delta_k;  /* on at this box - evaporator difference, off 1 K below */
} fridge_fan_cfg_t;

typedef struct {
    bool known;    /* the device knows whether the compressor runs (local stage) */
    bool running;  /* ... and it does */
    bool box_valid;
    float box_k;
    bool evap_valid;
    float evap_k;
} fridge_fan_in_t;

typedef struct {
    bool running;
    bool started_once;   /* a start was seen since the compressor state became known */
    bool stopped_once;   /* a stop was seen since the compressor state became known */
    int64_t start_ms;
    int64_t stop_ms;
    bool evap_on;        /* the evaporator rule, with its hysteresis */
} fridge_fan_t;

void fridge_fan_init(fridge_fan_t *f);

/* One step, about once a second. Returns whether the fan should run. */
bool fridge_fan_step(fridge_fan_t *f, const fridge_fan_cfg_t *cfg, int64_t now_ms, const fridge_fan_in_t *in);

/* The config value ("auto", "start", ...); anything unknown is auto. */
fridge_fan_mode_t fridge_fan_mode_parse(const char *s);
const char *fridge_fan_mode_name(fridge_fan_mode_t m);

#ifdef __cplusplus
}
#endif
