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
    return check_summary();
}
