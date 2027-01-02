/* SPDX-FileCopyrightText: 2026 Thomas Christoffel */
/* SPDX-License-Identifier: Apache-2.0 */
#include "fridge_logic/controller.h"

#include <stddef.h>

/* A due rest starts only this far below rest_max_k, so a box near the limit
 * cools down first instead of hovering there between short rests. */
#define REST_START_MARGIN_K 2.0f

void fridge_ctrl_init(fridge_ctrl_t *c, int64_t now_ms)
{
    c->k1_on = false;
    c->demand = false;
    c->stage = FRIDGE_STAGE_THERMOSTAT;
    c->reason = FRIDGE_REASON_BOOT;
    c->k1_since_ms = now_ms;
    c->had_valid = false;
    c->forced = false;
    c->resting = false;
    c->rest_block = false;
    c->run_ms = 0;
    c->last_ms = now_ms;
}

static void set_k1(fridge_ctrl_t *c, bool on, int64_t now_ms)
{
    c->k1_on = on;
    c->k1_since_ms = now_ms;
    if (on) {
        /* Every block restarts the count to the next rest. */
        c->run_ms = 0;
        c->rest_block = c->resting;
    } else {
        c->rest_block = false;
    }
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

    /* Time since the last change of K1 and since the last step; a clock
     * that went backwards counts as no time, so the minimum times hold. */
    int64_t held_ms = now_ms - c->k1_since_ms;
    if (held_ms < 0) {
        held_ms = 0;
    }
    int64_t step_ms = now_ms - c->last_ms;
    if (step_ms < 0) {
        step_ms = 0;
    }
    c->last_ms = now_ms;

    /* Forced rest. It counts only while the controller wants cooling and K1
     * lets the compressor run. */
    if (box_valid && c->demand && !c->k1_on) {
        c->run_ms += step_ms;
    }
    bool too_warm = box_valid && box_k > cfg->rest_max_k;
    uint32_t rest_s = cfg->rest_s < cfg->max_block_s ? cfg->rest_s : cfg->max_block_s;
    if (c->resting) {
        /* Ends when done, cut short (too warm, no box value) or satisfied
         * anyway (from then on a normal block). The block of the rest
         * already restarted the count, so a rest cut short comes back only
         * after a full rest_after_s. The minimum pause below still holds K1
         * for its time. */
        if ((c->k1_on && held_ms >= (int64_t)rest_s * 1000) || !box_valid || too_warm || !c->demand) {
            c->resting = false;
        }
    } else if (cfg->rest_after_s > 0 && box_valid && c->demand && !c->k1_on &&
               held_ms >= (int64_t)cfg->min_run_s * 1000 && /* decide only when K1 may block */
               box_k <= cfg->rest_max_k - REST_START_MARGIN_K && c->run_ms >= (int64_t)cfg->rest_after_s * 1000) {
        c->resting = true;
    }
    if (c->resting) {
        want_k1 = true;
        reason = FRIDGE_REASON_REST;
    } else if (box_valid && !c->demand) {
        c->rest_block = false; /* at the setpoint: a normal block from here */
    }

    if (!want_k1) {
        c->forced = false;
    }

    if (c->k1_on) {
        if (!want_k1) {
            /* The maximum block wins over a longer minimum pause. */
            uint32_t pause_s = cfg->min_pause_s < cfg->max_block_s ? cfg->min_pause_s : cfg->max_block_s;
            if (held_ms >= (int64_t)pause_s * 1000) {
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
    case FRIDGE_REASON_REST:
        return "forced rest after a long run: compressor blocked";
    }
    return "";
}
