/* SPDX-FileCopyrightText: 2026 Thomas Christoffel */
/* SPDX-License-Identifier: Apache-2.0 */
#include <stdbool.h>
#include <stdint.h>

#include "check.h"
#include "fridge_logic/controller.h"

#define C0 273.15f
#define S(sec) ((int64_t)(sec) * 1000)

/* Setpoint 12 °C, on at 13, off at 11; 3 min run, 5 min pause, 60 min
 * block: the values the plan proposes. */
static const fridge_ctrl_cfg_t CFG = {
    .setpoint_k = C0 + 12.0f,
    .hyst_on_k = 1.0f,
    .hyst_off_k = 1.0f,
    .min_run_s = 180,
    .min_pause_s = 300,
    .max_block_s = 3600,
};

static const float WARM = C0 + 14.0f;
static const float COLD = C0 + 10.0f;
static const float MID = C0 + 12.0f;

/* Steps once a second over [from_s, to_s). */
static void run(fridge_ctrl_t *c, int from_s, int to_s, bool valid, float k)
{
    for (int t = from_s; t < to_s; t++) {
        fridge_ctrl_step(c, &CFG, S(t), valid, k);
    }
}

static void test_boot_releases_until_valid(void)
{
    fridge_ctrl_t c;
    fridge_ctrl_init(&c, 0);
    CHECK(!c.k1_on);
    run(&c, 0, 600, false, 0.0f);
    CHECK(!c.k1_on);
    CHECK(c.stage == FRIDGE_STAGE_THERMOSTAT);
    CHECK(c.reason == FRIDGE_REASON_BOOT);
    CHECK(!c.demand);
}

static void test_first_block_waits_min_run_from_boot(void)
{
    fridge_ctrl_t c;
    fridge_ctrl_init(&c, 0);
    run(&c, 0, 179, true, COLD);
    CHECK(!c.k1_on);
    CHECK(c.stage == FRIDGE_STAGE_LOCAL);
    CHECK(c.reason == FRIDGE_REASON_MIN_RUN);
    run(&c, 179, 181, true, COLD);
    CHECK(c.k1_on);
    CHECK(c.reason == FRIDGE_REASON_SATISFIED);
    CHECK(c.k1_since_ms == S(180));
}

static void test_warm_box_keeps_compressor_allowed(void)
{
    fridge_ctrl_t c;
    fridge_ctrl_init(&c, 0);
    run(&c, 0, 1000, true, WARM);
    CHECK(!c.k1_on);
    CHECK(c.demand);
    CHECK(c.reason == FRIDGE_REASON_COOLING);
}

static void test_hysteresis_band_keeps_state(void)
{
    fridge_ctrl_t c;
    fridge_ctrl_init(&c, 0);
    run(&c, 0, 10, true, WARM);
    CHECK(c.demand);
    run(&c, 10, 400, true, MID);
    CHECK(c.demand);
    CHECK(!c.k1_on);
    run(&c, 400, 410, true, C0 + 11.0f); /* exactly the off threshold */
    CHECK(!c.demand);
    CHECK(c.k1_on);
    run(&c, 410, 900, true, MID);
    CHECK(!c.demand);
    CHECK(c.k1_on);
    run(&c, 900, 901, true, C0 + 13.0f); /* exactly the on threshold */
    CHECK(c.demand);
    CHECK(!c.k1_on);
}

static void test_min_pause_before_release(void)
{
    fridge_ctrl_t c;
    fridge_ctrl_init(&c, 0);
    run(&c, 0, 200, true, COLD); /* blocked at 180 */
    CHECK(c.k1_on);
    run(&c, 200, 479, true, WARM);
    CHECK(c.k1_on);
    CHECK(c.demand);
    CHECK(c.reason == FRIDGE_REASON_MIN_PAUSE);
    run(&c, 479, 481, true, WARM); /* 180 + 300 */
    CHECK(!c.k1_on);
    CHECK(c.reason == FRIDGE_REASON_COOLING);
}

static void test_max_block_forces_a_run(void)
{
    fridge_ctrl_t c;
    fridge_ctrl_init(&c, 0);
    run(&c, 0, 181, true, COLD); /* blocked at 180 */
    run(&c, 181, 180 + 3599, true, COLD);
    CHECK(c.k1_on);
    run(&c, 180 + 3599, 180 + 3601, true, COLD);
    CHECK(!c.k1_on);
    CHECK(c.forced);
    CHECK(c.reason == FRIDGE_REASON_MAX_BLOCK);
    /* The forced run lasts the minimum run, then the block resumes. */
    run(&c, 180 + 3601, 180 + 3600 + 179, true, COLD);
    CHECK(!c.k1_on);
    CHECK(c.reason == FRIDGE_REASON_MAX_BLOCK);
    run(&c, 180 + 3600 + 179, 180 + 3600 + 181, true, COLD);
    CHECK(c.k1_on);
    CHECK(!c.forced);
    CHECK(c.reason == FRIDGE_REASON_SATISFIED);
}

static void test_demand_ends_forced_run(void)
{
    fridge_ctrl_t c;
    fridge_ctrl_init(&c, 0);
    run(&c, 0, 180 + 3601, true, COLD);
    CHECK(c.forced);
    run(&c, 180 + 3601, 180 + 3602, true, WARM);
    CHECK(!c.forced);
    CHECK(c.reason == FRIDGE_REASON_COOLING);
}

static void test_sensor_loss_while_blocked_releases_after_pause(void)
{
    fridge_ctrl_t c;
    fridge_ctrl_init(&c, 0);
    run(&c, 0, 181, true, COLD); /* blocked at 180 */
    run(&c, 181, 479, false, 0.0f);
    CHECK(c.k1_on);
    CHECK(c.stage == FRIDGE_STAGE_THERMOSTAT);
    CHECK(c.reason == FRIDGE_REASON_MIN_PAUSE);
    run(&c, 479, 481, false, 0.0f);
    CHECK(!c.k1_on);
    CHECK(c.reason == FRIDGE_REASON_SENSOR);
    /* It stays released for as long as the value is missing. */
    run(&c, 481, 20000, false, 0.0f);
    CHECK(!c.k1_on);
    CHECK(c.reason == FRIDGE_REASON_SENSOR);
}

static void test_sensor_loss_while_released(void)
{
    fridge_ctrl_t c;
    fridge_ctrl_init(&c, 0);
    run(&c, 0, 100, true, WARM);
    run(&c, 100, 101, false, 0.0f);
    CHECK(!c.k1_on);
    CHECK(!c.demand);
    CHECK(c.reason == FRIDGE_REASON_SENSOR);
}

static void test_clock_backwards_holds(void)
{
    fridge_ctrl_t c;
    fridge_ctrl_init(&c, S(1000));
    fridge_ctrl_step(&c, &CFG, S(10), true, COLD);
    CHECK(!c.k1_on);
    CHECK(c.reason == FRIDGE_REASON_MIN_RUN);
}

static void test_names(void)
{
    CHECK(fridge_stage_name(FRIDGE_STAGE_LOCAL)[0] == 'l');
    CHECK(fridge_stage_name(FRIDGE_STAGE_THERMOSTAT)[0] == 't');
    for (int r = FRIDGE_REASON_BOOT; r <= FRIDGE_REASON_MAX_BLOCK; r++) {
        CHECK(fridge_reason_text((fridge_reason_t)r)[0] != '\0');
    }
}

/* Forced rest: after 60 min cooling, 15 min rest; ends above 17 °C, starts
 * only at 15 °C or below. WARM (14 °C) may rest, HOT (18 °C) may not. */
static fridge_ctrl_cfg_t rest_cfg(void)
{
    fridge_ctrl_cfg_t r = CFG;
    r.rest_after_s = 3600;
    r.rest_s = 900;
    r.rest_max_k = C0 + 17.0f;
    return r;
}

static const float HOT = C0 + 18.0f;
static const float NEAR_LIMIT = C0 + 16.0f; /* below the limit, above the start */

static void run_cfg(fridge_ctrl_t *c, const fridge_ctrl_cfg_t *cfg, int from_s, int to_s, bool valid, float k)
{
    for (int t = from_s; t < to_s; t++) {
        fridge_ctrl_step(c, cfg, S(t), valid, k);
    }
}

static void test_rest_off_by_default(void)
{
    fridge_ctrl_t c;
    fridge_ctrl_init(&c, 0);
    run(&c, 0, 5 * 3600, true, WARM);
    CHECK(!c.k1_on);
    CHECK(!c.rest_block);
}

static void test_rest_starts_and_ends(void)
{
    fridge_ctrl_cfg_t r = rest_cfg();
    fridge_ctrl_t c;
    fridge_ctrl_init(&c, 0);
    run_cfg(&c, &r, 0, 3600, true, WARM);
    CHECK(!c.k1_on);
    run_cfg(&c, &r, 3600, 3601, true, WARM);
    CHECK(c.k1_on);
    CHECK(c.rest_block);
    CHECK(c.reason == FRIDGE_REASON_REST);
    run_cfg(&c, &r, 3601, 4500, true, WARM);
    CHECK(c.k1_on);
    CHECK(c.reason == FRIDGE_REASON_REST);
    run_cfg(&c, &r, 4500, 4501, true, WARM);
    CHECK(!c.k1_on);
    CHECK(!c.rest_block);
    CHECK(c.reason == FRIDGE_REASON_COOLING);
    /* The count starts again at the release. */
    run_cfg(&c, &r, 4501, 8100, true, WARM);
    CHECK(!c.k1_on);
    run_cfg(&c, &r, 8100, 8101, true, WARM);
    CHECK(c.k1_on);
    CHECK(c.reason == FRIDGE_REASON_REST);
}

static void test_no_rest_while_too_warm(void)
{
    fridge_ctrl_cfg_t r = rest_cfg();
    fridge_ctrl_t c;
    fridge_ctrl_init(&c, 0);
    run_cfg(&c, &r, 0, 3 * 3600, true, HOT);
    CHECK(!c.k1_on);
    /* Just below the limit a due rest still waits ... */
    run_cfg(&c, &r, 3 * 3600, 4 * 3600, true, NEAR_LIMIT);
    CHECK(!c.k1_on);
    /* ... and starts 2 K below it. */
    run_cfg(&c, &r, 4 * 3600, 4 * 3600 + 1, true, WARM);
    CHECK(c.k1_on);
    CHECK(c.reason == FRIDGE_REASON_REST);
}

static void test_rest_ends_when_too_warm(void)
{
    fridge_ctrl_cfg_t r = rest_cfg();
    fridge_ctrl_t c;
    fridge_ctrl_init(&c, 0);
    run_cfg(&c, &r, 0, 3700, true, WARM);
    CHECK(c.k1_on);
    /* Too warm 100 s into the rest: the minimum pause still holds. */
    run_cfg(&c, &r, 3700, 3900, true, HOT);
    CHECK(c.k1_on);
    CHECK(c.rest_block);
    CHECK(c.reason == FRIDGE_REASON_MIN_PAUSE);
    run_cfg(&c, &r, 3900, 3901, true, HOT);
    CHECK(!c.k1_on);
    CHECK(c.reason == FRIDGE_REASON_COOLING);
    /* Cut short, the count starts again: the next rest only after a full
     * hour of cooling. */
    run_cfg(&c, &r, 3901, 7500, true, WARM);
    CHECK(!c.k1_on);
    CHECK(c.reason == FRIDGE_REASON_COOLING);
    run_cfg(&c, &r, 7500, 7501, true, WARM);
    CHECK(c.k1_on);
    CHECK(c.reason == FRIDGE_REASON_REST);
}

static void test_rest_ends_on_sensor_loss(void)
{
    fridge_ctrl_cfg_t r = rest_cfg();
    fridge_ctrl_t c;
    fridge_ctrl_init(&c, 0);
    run_cfg(&c, &r, 0, 3700, true, WARM);
    CHECK(c.k1_on);
    run_cfg(&c, &r, 3700, 3900, false, 0.0f);
    CHECK(c.k1_on);
    CHECK(c.stage == FRIDGE_STAGE_THERMOSTAT);
    run_cfg(&c, &r, 3900, 3901, false, 0.0f);
    CHECK(!c.k1_on);
    CHECK(c.reason == FRIDGE_REASON_SENSOR);
    /* The thermostat rules: no rest without a box value. */
    run_cfg(&c, &r, 3901, 3 * 3600, false, 0.0f);
    CHECK(!c.k1_on);
}

static void test_rest_capped_by_max_block(void)
{
    fridge_ctrl_cfg_t r = rest_cfg();
    r.rest_s = 7200;
    fridge_ctrl_t c;
    fridge_ctrl_init(&c, 0);
    run_cfg(&c, &r, 0, 7200, true, WARM);
    CHECK(c.k1_on);
    CHECK(c.reason == FRIDGE_REASON_REST);
    run_cfg(&c, &r, 7200, 7201, true, WARM);
    CHECK(!c.k1_on);
    CHECK(c.reason == FRIDGE_REASON_COOLING);
}

/* The box with the rates measured on board: +0.12 K/min while blocked,
 * -0.14 K/min while the compressor runs. Due rest while the box hovers at
 * the too-warm limit must not hold it there: it reaches the setpoint. */
static void test_rest_does_not_hold_box_at_warm_limit(void)
{
    fridge_ctrl_cfg_t r = rest_cfg();
    fridge_ctrl_t c;
    fridge_ctrl_init(&c, 0);
    /* An hour above the limit: the rest is due. */
    run_cfg(&c, &r, 0, 3600, true, HOT);
    float box = HOT;
    float lowest = box;
    for (int t = 3600; t < 4 * 3600; t++) {
        fridge_ctrl_step(&c, &r, S(t), true, box);
        box += c.k1_on ? 0.12f / 60.0f : -0.14f / 60.0f;
        if (box < lowest) {
            lowest = box;
        }
    }
    CHECK(lowest <= r.setpoint_k);
}

static void test_setpoint_during_rest_is_normal_block(void)
{
    fridge_ctrl_cfg_t r = rest_cfg();
    fridge_ctrl_t c;
    fridge_ctrl_init(&c, 0);
    run_cfg(&c, &r, 0, 3700, true, WARM);
    CHECK(c.rest_block);
    run_cfg(&c, &r, 3700, 3701, true, COLD);
    CHECK(c.k1_on);
    CHECK(!c.rest_block);
    CHECK(c.reason == FRIDGE_REASON_SATISFIED);
}

static void test_setpoint_at_rest_end_is_normal_block(void)
{
    fridge_ctrl_cfg_t r = rest_cfg();
    r.rest_s = 120; /* shorter than the minimum pause */
    fridge_ctrl_t c;
    fridge_ctrl_init(&c, 0);
    run_cfg(&c, &r, 0, 3721, true, WARM);
    CHECK(c.k1_on);
    CHECK(c.rest_block);
    CHECK(c.reason == FRIDGE_REASON_MIN_PAUSE);
    /* The rest is over, the minimum pause still holds; then the setpoint. */
    run_cfg(&c, &r, 3721, 3722, true, COLD);
    CHECK(c.k1_on);
    CHECK(!c.rest_block);
    CHECK(c.reason == FRIDGE_REASON_SATISFIED);
}

static void test_min_pause_capped_by_max_block(void)
{
    fridge_ctrl_cfg_t r = CFG;
    r.min_pause_s = 900;
    r.max_block_s = 600;
    fridge_ctrl_t c;
    fridge_ctrl_init(&c, 0);
    run_cfg(&c, &r, 0, 181, true, COLD);
    CHECK(c.k1_on);
    /* Demand back early: the block ends at max_block_s, not min_pause_s. */
    run_cfg(&c, &r, 181, 780, true, WARM);
    CHECK(c.k1_on);
    run_cfg(&c, &r, 780, 781, true, WARM);
    CHECK(!c.k1_on);
}

/* A rest due before the minimum run is over is decided when K1 may block,
 * not before: the box and the setting of that moment count. */
static void test_rest_due_within_min_run(void)
{
    fridge_ctrl_cfg_t r = rest_cfg();
    r.rest_after_s = 60;
    fridge_ctrl_t c;
    fridge_ctrl_init(&c, 0);
    run_cfg(&c, &r, 0, 100, true, WARM);
    CHECK(!c.k1_on);
    CHECK(c.reason == FRIDGE_REASON_COOLING);
    run_cfg(&c, &r, 100, 300, true, NEAR_LIMIT);
    CHECK(!c.k1_on);
    run_cfg(&c, &r, 300, 301, true, WARM);
    CHECK(c.k1_on);
    CHECK(c.reason == FRIDGE_REASON_REST);

    /* Switched off while it was due: no rest. */
    fridge_ctrl_init(&c, 0);
    run_cfg(&c, &r, 0, 100, true, WARM);
    r.rest_after_s = 0;
    run_cfg(&c, &r, 100, 300, true, WARM);
    CHECK(!c.k1_on);
}

static void test_normal_block_restarts_count(void)
{
    fridge_ctrl_cfg_t r = rest_cfg();
    fridge_ctrl_t c;
    fridge_ctrl_init(&c, 0);
    run_cfg(&c, &r, 0, 3000, true, WARM);
    run_cfg(&c, &r, 3000, 3400, true, COLD);
    CHECK(c.k1_on);
    CHECK(c.reason == FRIDGE_REASON_SATISFIED);
    /* Warm again from 3400: released at once (pause over), count from 0. */
    run_cfg(&c, &r, 3400, 3401, true, WARM);
    CHECK(!c.k1_on);
    run_cfg(&c, &r, 3401, 3400 + 3600, true, WARM);
    CHECK(!c.k1_on);
    run_cfg(&c, &r, 3400 + 3600, 3400 + 3601, true, WARM);
    CHECK(c.k1_on);
    CHECK(c.reason == FRIDGE_REASON_REST);
}

int main(void)
{
    RUN(test_boot_releases_until_valid);
    RUN(test_first_block_waits_min_run_from_boot);
    RUN(test_warm_box_keeps_compressor_allowed);
    RUN(test_hysteresis_band_keeps_state);
    RUN(test_min_pause_before_release);
    RUN(test_max_block_forces_a_run);
    RUN(test_demand_ends_forced_run);
    RUN(test_sensor_loss_while_blocked_releases_after_pause);
    RUN(test_sensor_loss_while_released);
    RUN(test_clock_backwards_holds);
    RUN(test_names);
    RUN(test_rest_off_by_default);
    RUN(test_rest_starts_and_ends);
    RUN(test_no_rest_while_too_warm);
    RUN(test_rest_ends_when_too_warm);
    RUN(test_rest_ends_on_sensor_loss);
    RUN(test_rest_capped_by_max_block);
    RUN(test_rest_does_not_hold_box_at_warm_limit);
    RUN(test_setpoint_during_rest_is_normal_block);
    RUN(test_rest_due_within_min_run);
    RUN(test_normal_block_restarts_count);
    RUN(test_setpoint_at_rest_end_is_normal_block);
    RUN(test_min_pause_capped_by_max_block);
    return check_summary();
}
