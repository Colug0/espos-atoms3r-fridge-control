/* SPDX-FileCopyrightText: 2026 Thomas Christoffel */
/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The compressor controller: pure logic, no ESP-IDF, tested on the host
 * (test/host).
 *
 * Relay K1 sits with its NC contact in series with the mechanical thermostat
 * in the C-T loop of the Secop electronic unit. K1 released (coil off) leaves
 * the loop to the thermostat, so the compressor MAY run; K1 energised opens
 * the loop and the compressor stops. The controller therefore only ever
 * blocks: it cannot start a compressor the thermostat holds off. That is why
 * the thermostat is set colder than the setpoint and stays the fallback.
 *
 * Stages (docs: kuehlschrank.md, "Steuerung"):
 *   local       two-point control on the box air sensor around the setpoint
 *               from the config (stage 2 of the plan),
 *   thermostat  no valid box value: K1 released, the thermostat rules
 *               (stage 3). Also from boot until the first valid value.
 * Stage 1 (setpoint from Signal K) comes with the server-side plugin.
 *
 * Protection in every stage: every change of K1 waits for the minimum run
 * (after a release) or the minimum pause (after a block), and a block that
 * lasted max_block_s is released whatever the controller wants. If the two
 * conflict (min_pause_s > max_block_s) the maximum block wins: K1 never
 * blocks longer than max_block_s, the thermostat keeps the last word.
 *
 * Forced rest (local stage only, off with rest_after_s 0): after the
 * compressor was allowed for rest_after_s while the controller wanted
 * cooling, K1 blocks it for rest_s (at most max_block_s), then control goes
 * on as before. A due rest starts only once the box is 2 K below rest_max_k;
 * it ends early (after the minimum pause) when the box rises above
 * rest_max_k or its value is lost. Every block, a rest cut short included,
 * restarts the count, and so does a restart.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    FRIDGE_STAGE_LOCAL = 2,
    FRIDGE_STAGE_THERMOSTAT = 3,
} fridge_stage_t;

typedef enum {
    FRIDGE_REASON_BOOT,         /* no valid box value since start */
    FRIDGE_REASON_SENSOR,       /* box value invalid or stale */
    FRIDGE_REASON_COOLING,      /* above setpoint: compressor allowed */
    FRIDGE_REASON_SATISFIED,    /* below setpoint: compressor blocked */
    FRIDGE_REASON_MIN_RUN,      /* wants to block, waits for the minimum run */
    FRIDGE_REASON_MIN_PAUSE,    /* wants to release, waits for the minimum pause */
    FRIDGE_REASON_MAX_BLOCK,    /* released because the block lasted too long */
    FRIDGE_REASON_REST,         /* forced rest after a long run */
} fridge_reason_t;

typedef struct {
    float setpoint_k;   /* box air setpoint, kelvin */
    float hyst_on_k;    /* demand on at setpoint + hyst_on_k */
    float hyst_off_k;   /* demand off at setpoint - hyst_off_k */
    uint32_t min_run_s;   /* K1 stays released at least this long */
    uint32_t min_pause_s; /* K1 stays energised at least this long */
    uint32_t max_block_s; /* K1 is released after this long energised */
    uint32_t rest_after_s; /* forced rest after this long cooling; 0 = never */
    uint32_t rest_s;       /* length of the forced rest */
    float rest_max_k;      /* a rest ends above this and starts only 2 K below */
} fridge_ctrl_cfg_t;

typedef struct {
    /* Outputs. */
    bool k1_on;               /* K1 energised = compressor blocked */
    bool demand;              /* the two-point controller wants cooling */
    fridge_stage_t stage;
    fridge_reason_t reason;
    /* State. */
    int64_t k1_since_ms;      /* last change of k1_on (boot counts as a release) */
    bool had_valid;
    bool forced;              /* inside the run that max_block_s forced */
    bool resting;             /* a forced rest wants K1 energised */
    bool rest_block;          /* K1 is energised for a forced rest (until released) */
    int64_t run_ms;           /* cooling with K1 released since the last block */
    int64_t last_ms;          /* time of the previous step */
} fridge_ctrl_t;

/* Starts with K1 released, as the hardware is at power-on. */
void fridge_ctrl_init(fridge_ctrl_t *c, int64_t now_ms);

/* One control step. box_valid false means no usable box value
 * (fridge_value_valid() decides). Call it about once a second. */
void fridge_ctrl_step(fridge_ctrl_t *c, const fridge_ctrl_cfg_t *cfg, int64_t now_ms, bool box_valid, float box_k);

/* "local" / "thermostat": the value of electrical.refrigerator.control.stage. */
const char *fridge_stage_name(fridge_stage_t s);

/* A short English sentence for electrical.refrigerator.control.reason. */
const char *fridge_reason_text(fridge_reason_t r);

#ifdef __cplusplus
}
#endif
