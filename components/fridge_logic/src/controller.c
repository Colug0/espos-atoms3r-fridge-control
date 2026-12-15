/* SPDX-FileCopyrightText: 2026 Thomas Christoffel */
/* SPDX-License-Identifier: Apache-2.0 */
#include "fridge_logic/controller.h"

#include <stddef.h>

void fridge_ctrl_init(fridge_ctrl_t *c, int64_t now_ms)
{
    c->k1_on = false;
    c->demand = false;
    c->stage = FRIDGE_STAGE_THERMOSTAT;
    c->reason = FRIDGE_REASON_BOOT;
    c->k1_since_ms = now_ms;
    c->had_valid = false;
    c->forced = false;
}

static void set_k1(fridge_ctrl_t *c, bool on, int64_t now_ms)
{
    c->k1_on = on;
    c->k1_since_ms = now_ms;
}

void fridge_ctrl_step(fridge_ctrl_t *c, const fridge_ctrl_cfg_t *cfg, int64_t now_ms, bool box_valid, float box_k)
{
    bool want_k1;
    fridge_reason_t reason;

    if (!box_valid) {
        c->stage = FRIDGE_STAGE_THERMOSTAT;
        c->demand = false;
        want_k1 = false;
        reason = c->had_valid ? FRIDGE_REASON_SENSOR : FRIDGE_REASON_BOOT;
    } else {
        c->had_valid = true;
        c->stage = FRIDGE_STAGE_LOCAL;
        if (box_k >= cfg->setpoint_k + cfg->hyst_on_k) {
            c->demand = true;
        } else if (box_k <= cfg->setpoint_k - cfg->hyst_off_k) {
            c->demand = false;
        }
        want_k1 = !c->demand;
        reason = c->demand ? FRIDGE_REASON_COOLING : FRIDGE_REASON_SATISFIED;
    }
    if (!want_k1) {
        c->forced = false;
    }

    /* Time since the last change of K1; a clock that went backwards counts
     * as no time, so the minimum times hold. */
    int64_t held_ms = now_ms - c->k1_since_ms;
    if (held_ms < 0) {
        held_ms = 0;
    }

    if (c->k1_on) {
        if (!want_k1) {
            if (held_ms >= (int64_t)cfg->min_pause_s * 1000) {
                set_k1(c, false, now_ms);
            } else {
                reason = FRIDGE_REASON_MIN_PAUSE;
            }
        } else if (held_ms >= (int64_t)cfg->max_block_s * 1000) {
            set_k1(c, false, now_ms);
            c->forced = true;
            reason = FRIDGE_REASON_MAX_BLOCK;
        }
    } else if (want_k1) {
        if (held_ms >= (int64_t)cfg->min_run_s * 1000) {
            set_k1(c, true, now_ms);
            c->forced = false;
        } else {
            reason = c->forced ? FRIDGE_REASON_MAX_BLOCK : FRIDGE_REASON_MIN_RUN;
        }
    }
    c->reason = reason;
}

const char *fridge_stage_name(fridge_stage_t s)
{
    return s == FRIDGE_STAGE_LOCAL ? "local" : "thermostat";
}

const char *fridge_reason_text(fridge_reason_t r)
{
    switch (r) {
    case FRIDGE_REASON_BOOT:
        return "no valid box temperature since start: thermostat controls";
    case FRIDGE_REASON_SENSOR:
        return "box temperature invalid or stale: thermostat controls";
    case FRIDGE_REASON_COOLING:
        return "above setpoint: compressor allowed";
    case FRIDGE_REASON_SATISFIED:
        return "below setpoint: compressor blocked";
    case FRIDGE_REASON_MIN_RUN:
        return "below setpoint: waiting for the minimum run";
    case FRIDGE_REASON_MIN_PAUSE:
        return "waiting for the minimum pause before allowing the compressor";
    case FRIDGE_REASON_MAX_BLOCK:
        return "maximum block time reached: compressor allowed";
    }
    return "";
}
