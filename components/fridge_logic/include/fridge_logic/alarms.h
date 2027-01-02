/* SPDX-FileCopyrightText: 2026 Thomas Christoffel */
/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The alarms the device raises itself, with the piezo, the display and as
 * Signal K notifications under notifications.refrigerator.<key>. Pure logic,
 * tested on the host.
 *
 * "controlOffline" and "noCurrent" are the server's to raise: the device
 * cannot report its own absence, and it does not see the compressor current.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    FRIDGE_ALARM_TOO_WARM,
    FRIDGE_ALARM_TOO_COLD,
    FRIDGE_ALARM_LONG_RUN,
    FRIDGE_ALARM_SENSOR,
    FRIDGE_ALARM_COUNT,
} fridge_alarm_id_t;

typedef enum {
    FRIDGE_LEVEL_NORMAL,
    FRIDGE_LEVEL_WARN,
    FRIDGE_LEVEL_ALARM,
} fridge_level_t;

typedef struct {
    float too_warm_k;      /* box above this ... */
    uint32_t too_warm_s;   /* ... for this long: alarm */
    float too_cold_k;      /* box below this ... */
    uint32_t too_cold_s;   /* ... for this long: alarm */
    uint32_t long_run_s;   /* cooling allowed and wanted this long without a break: warning */
    uint32_t sensor_s;     /* box value missing this long: alarm; evaporator: warning (covers the start) */
} fridge_alarm_cfg_t;

/* Inputs of one step. */
typedef struct {
    bool box_valid;
    float box_k;
    bool cooling;          /* stage local, demand, K1 released */
    bool resting;          /* K1 energised for a forced rest: keeps the long-run count */
    bool evap_fault;       /* an assigned evaporator sensor gives no value */
} fridge_alarm_in_t;

typedef struct {
    fridge_level_t level[FRIDGE_ALARM_COUNT];
    bool acked[FRIDGE_ALARM_COUNT];
    int64_t since_ms[FRIDGE_ALARM_COUNT]; /* condition true since; -1 = not true */
    int64_t evap_since_ms;                /* evaporator fault since; -1 = none */
} fridge_alarms_t;

/* A cleared too-warm or too-cold alarm needs the box this far back inside
 * the limit, so a value at the threshold does not toggle it. */
#define FRIDGE_ALARM_HYST_K 0.5f

void fridge_alarms_init(fridge_alarms_t *a);

/* Returns true when any level changed (publish the notifications then). */
bool fridge_alarms_step(fridge_alarms_t *a, const fridge_alarm_cfg_t *cfg, int64_t now_ms,
                        const fridge_alarm_in_t *in);

/* Quiets the piezo for every alarm active now. A new alarm, or one that
 * rises from warn to alarm, sounds again. */
void fridge_alarms_ack(fridge_alarms_t *a);

/* Any active alarm not yet acknowledged: the piezo sounds. Returns its id,
 * the most severe first, or -1. */
int fridge_alarms_sounding(const fridge_alarms_t *a);

/* The worst active alarm for the display, acknowledged or not, or -1. */
int fridge_alarms_worst(const fridge_alarms_t *a);

/* The notification key: "tooWarm", "tooCold", "longRun", "sensorFault". */
const char *fridge_alarm_key(fridge_alarm_id_t id);

/* "normal" / "warn" / "alarm", the Signal K notification state. */
const char *fridge_level_name(fridge_level_t l);

/*
 * A sensor value is usable when it was read within stale_s and lies inside
 * [min_k, max_k]. last_ok_ms < 0 means never read. A DS18B20 that drops off
 * the bus sends nothing, so the age is what catches it.
 */
bool fridge_value_valid(int64_t now_ms, int64_t last_ok_ms, float value_k, uint32_t stale_s, float min_k,
                        float max_k);

#ifdef __cplusplus
}
#endif
