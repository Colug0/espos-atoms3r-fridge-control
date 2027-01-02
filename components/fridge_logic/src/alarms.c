/* SPDX-FileCopyrightText: 2026 Thomas Christoffel */
/* SPDX-License-Identifier: Apache-2.0 */
#include "fridge_logic/alarms.h"

#include <stddef.h>

void fridge_alarms_init(fridge_alarms_t *a)
{
    for (int i = 0; i < FRIDGE_ALARM_COUNT; i++) {
        a->level[i] = FRIDGE_LEVEL_NORMAL;
        a->acked[i] = false;
        a->since_ms[i] = -1;
    }
    a->evap_since_ms = -1;
}

/* Tracks in *since how long `cond` has held; true once it held for delay_s. */
static bool held(int64_t *since, bool cond, int64_t now_ms, uint32_t delay_s)
{
    if (!cond) {
        *since = -1;
        return false;
    }
    if (*since < 0) {
        *since = now_ms;
    }
    return now_ms - *since >= (int64_t)delay_s * 1000;
}

static bool held_for(fridge_alarms_t *a, int id, bool cond, int64_t now_ms, uint32_t delay_s)
{
    return held(&a->since_ms[id], cond, now_ms, delay_s);
}

static bool set_level(fridge_alarms_t *a, int id, fridge_level_t level)
{
    if (a->level[id] == level) {
        return false;
    }
    if (level > a->level[id] || level == FRIDGE_LEVEL_NORMAL) {
        a->acked[id] = false;
    }
    a->level[id] = level;
    return true;
}

bool fridge_alarms_step(fridge_alarms_t *a, const fridge_alarm_cfg_t *cfg, int64_t now_ms,
                        const fridge_alarm_in_t *in)
{
    bool changed = false;
    fridge_level_t l;

    /* Too warm / too cold: only on a valid value; a missing one is the
     * sensor alarm's business, and the old state means nothing then. */
    if (in->box_valid) {
        bool warm = in->box_k > cfg->too_warm_k;
        bool keep = a->level[FRIDGE_ALARM_TOO_WARM] != FRIDGE_LEVEL_NORMAL &&
                    in->box_k > cfg->too_warm_k - FRIDGE_ALARM_HYST_K;
        l = (held_for(a, FRIDGE_ALARM_TOO_WARM, warm, now_ms, cfg->too_warm_s) || keep) ? FRIDGE_LEVEL_ALARM
                                                                                         : FRIDGE_LEVEL_NORMAL;
        changed |= set_level(a, FRIDGE_ALARM_TOO_WARM, l);

        bool cold = in->box_k < cfg->too_cold_k;
        keep = a->level[FRIDGE_ALARM_TOO_COLD] != FRIDGE_LEVEL_NORMAL &&
               in->box_k < cfg->too_cold_k + FRIDGE_ALARM_HYST_K;
        l = (held_for(a, FRIDGE_ALARM_TOO_COLD, cold, now_ms, cfg->too_cold_s) || keep) ? FRIDGE_LEVEL_ALARM
                                                                                        : FRIDGE_LEVEL_NORMAL;
        changed |= set_level(a, FRIDGE_ALARM_TOO_COLD, l);
    } else {
        a->since_ms[FRIDGE_ALARM_TOO_WARM] = -1;
        a->since_ms[FRIDGE_ALARM_TOO_COLD] = -1;
        changed |= set_level(a, FRIDGE_ALARM_TOO_WARM, FRIDGE_LEVEL_NORMAL);
        changed |= set_level(a, FRIDGE_ALARM_TOO_COLD, FRIDGE_LEVEL_NORMAL);
    }

    /* A forced rest is no break: the long run it interrupts still points to
     * a compressor that cannot reach the setpoint, so it neither clears the
     * warning nor restarts the count. Only a normal block does. */
    if (!in->resting) {
        l = held_for(a, FRIDGE_ALARM_LONG_RUN, in->cooling, now_ms, cfg->long_run_s) ? FRIDGE_LEVEL_WARN
                                                                                     : FRIDGE_LEVEL_NORMAL;
        changed |= set_level(a, FRIDGE_ALARM_LONG_RUN, l);
    }

    /* The box sensor is the control sensor: its loss is an alarm. An
     * evaporator sensor only measures, so its loss is a warning. Both wait
     * sensor_s, so the first conversions after a start raise nothing. */
    bool evap_missing = held(&a->evap_since_ms, in->evap_fault, now_ms, cfg->sensor_s);
    if (held_for(a, FRIDGE_ALARM_SENSOR, !in->box_valid, now_ms, cfg->sensor_s)) {
        l = FRIDGE_LEVEL_ALARM;
    } else if (evap_missing) {
        l = FRIDGE_LEVEL_WARN;
    } else {
        l = FRIDGE_LEVEL_NORMAL;
    }
    changed |= set_level(a, FRIDGE_ALARM_SENSOR, l);
    return changed;
}

void fridge_alarms_ack(fridge_alarms_t *a)
{
    for (int i = 0; i < FRIDGE_ALARM_COUNT; i++) {
        if (a->level[i] != FRIDGE_LEVEL_NORMAL) {
            a->acked[i] = true;
        }
    }
}

static int worst(const fridge_alarms_t *a, bool unacked_only)
{
    /* Ties go to the lower id: too warm before too cold before long run
     * before the sensor. */
    int best = -1;
    for (int i = 0; i < FRIDGE_ALARM_COUNT; i++) {
        if (a->level[i] == FRIDGE_LEVEL_NORMAL || (unacked_only && a->acked[i])) {
            continue;
        }
        if (best < 0 || a->level[i] > a->level[best]) {
            best = i;
        }
    }
    return best;
}

int fridge_alarms_sounding(const fridge_alarms_t *a)
{
    return worst(a, true);
}

int fridge_alarms_worst(const fridge_alarms_t *a)
{
    return worst(a, false);
}

const char *fridge_alarm_key(fridge_alarm_id_t id)
{
    switch (id) {
    case FRIDGE_ALARM_TOO_WARM:
        return "tooWarm";
    case FRIDGE_ALARM_TOO_COLD:
        return "tooCold";
    case FRIDGE_ALARM_LONG_RUN:
        return "longRun";
    case FRIDGE_ALARM_SENSOR:
        return "sensorFault";
    case FRIDGE_ALARM_COUNT:
        break;
    }
    return "";
}

const char *fridge_level_name(fridge_level_t l)
{
    switch (l) {
    case FRIDGE_LEVEL_WARN:
        return "warn";
    case FRIDGE_LEVEL_ALARM:
        return "alarm";
    case FRIDGE_LEVEL_NORMAL:
        break;
    }
    return "normal";
}

bool fridge_value_valid(int64_t now_ms, int64_t last_ok_ms, float value_k, uint32_t stale_s, float min_k,
                        float max_k)
{
    if (last_ok_ms < 0 || now_ms - last_ok_ms > (int64_t)stale_s * 1000) {
        return false;
    }
    /* NaN fails both comparisons and so is refused too. */
    return value_k >= min_k && value_k <= max_k;
}
