/* SPDX-FileCopyrightText: 2026 Thomas Christoffel */
/* SPDX-License-Identifier: Apache-2.0 */
#include "fridge_logic/fan.h"

#include <stddef.h>
#include <string.h>

/* The evaporator rule switches off this far below its on difference. */
#define EVAP_HYST_K 1.0f

static const char *const NAMES[] = {
    [FRIDGE_FAN_AUTO] = "auto",
    [FRIDGE_FAN_OFF] = "off",
    [FRIDGE_FAN_ON] = "on",
    [FRIDGE_FAN_START] = "start",
    [FRIDGE_FAN_DELAY] = "delay",
    [FRIDGE_FAN_AFTERRUN] = "afterrun",
    [FRIDGE_FAN_AFTERONLY] = "afteronly",
    [FRIDGE_FAN_EVAP] = "evap",
};

void fridge_fan_init(fridge_fan_t *f)
{
    f->running = false;
    f->started_once = false;
    f->stopped_once = false;
    f->start_ms = 0;
    f->stop_ms = 0;
    f->evap_on = false;
}

static void track_compressor(fridge_fan_t *f, int64_t now_ms, const fridge_fan_in_t *in)
{
    if (!in->known) {
        /* Nothing is known about starts and stops: no timer may run on
         * from before. */
        f->running = false;
        f->started_once = false;
        f->stopped_once = false;
        return;
    }
    if (in->running && !f->running) {
        f->start_ms = now_ms;
        f->started_once = true;
    } else if (!in->running && f->running) {
        f->stop_ms = now_ms;
        f->stopped_once = true;
    }
    f->running = in->running;
}

static void track_evaporator(fridge_fan_t *f, const fridge_fan_cfg_t *cfg, const fridge_fan_in_t *in)
{
    if (!in->box_valid || !in->evap_valid) {
        f->evap_on = false;
        return;
    }
    float d = in->box_k - in->evap_k;
    if (d >= cfg->evap_delta_k) {
        f->evap_on = true;
    } else if (d < cfg->evap_delta_k - EVAP_HYST_K) {
        f->evap_on = false;
    }
}

bool fridge_fan_step(fridge_fan_t *f, const fridge_fan_cfg_t *cfg, int64_t now_ms, const fridge_fan_in_t *in)
{
    track_compressor(f, now_ms, in);
    track_evaporator(f, cfg, in);

    const int64_t x_ms = (int64_t)cfg->time_s * 1000;
    switch (cfg->mode) {
    case FRIDGE_FAN_OFF:
        return false;
    case FRIDGE_FAN_ON:
        return true;
    case FRIDGE_FAN_EVAP:
        return f->evap_on;
    default:
        break;
    }
    if (!in->known) {
        return f->evap_on;
    }
    bool after_stop = !f->running && f->stopped_once && now_ms - f->stop_ms < x_ms;
    switch (cfg->mode) {
    case FRIDGE_FAN_START:
        /* The full time, even when the compressor stops earlier. */
        return f->started_once && now_ms - f->start_ms < x_ms;
    case FRIDGE_FAN_DELAY:
        return f->running && now_ms - f->start_ms >= x_ms;
    case FRIDGE_FAN_AFTERRUN:
        return f->running || after_stop;
    case FRIDGE_FAN_AFTERONLY:
        return after_stop;
    case FRIDGE_FAN_AUTO:
    default:
        return f->running;
    }
}

fridge_fan_mode_t fridge_fan_mode_parse(const char *s)
{
    if (s) {
        for (size_t i = 0; i < sizeof(NAMES) / sizeof(NAMES[0]); i++) {
            if (strcmp(s, NAMES[i]) == 0) {
                return (fridge_fan_mode_t)i;
            }
        }
    }
    return FRIDGE_FAN_AUTO;
}

const char *fridge_fan_mode_name(fridge_fan_mode_t m)
{
    return (unsigned)m < sizeof(NAMES) / sizeof(NAMES[0]) ? NAMES[m] : "auto";
}
