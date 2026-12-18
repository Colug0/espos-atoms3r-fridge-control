/* SPDX-FileCopyrightText: 2026 Thomas Christoffel */
/* SPDX-License-Identifier: Apache-2.0 */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "check.h"
#include "fridge_logic/fan.h"

#define C0 273.15f
#define S(sec) ((int64_t)(sec) * 1000)

static fridge_fan_cfg_t cfg(fridge_fan_mode_t m)
{
    fridge_fan_cfg_t c = {.mode = m, .time_s = 300, .evap_delta_k = 3.0f};
    return c;
}

static fridge_fan_in_t comp(bool running)
{
    fridge_fan_in_t in = {.known = true, .running = running, .box_valid = true, .box_k = C0 + 12.0f,
                          .evap_valid = false, .evap_k = 0};
    return in;
}

/* Runs the compressor from 10 s to 1000 s; returns the fan at time `at`. */
static bool fan_at(fridge_fan_mode_t m, int at)
{
    fridge_fan_t f;
    fridge_fan_init(&f);
    fridge_fan_cfg_t c = cfg(m);
    bool on = false;
    for (int t = 0; t <= at; t++) {
        fridge_fan_in_t in = comp(t >= 10 && t < 1000);
        on = fridge_fan_step(&f, &c, S(t), &in);
    }
    return on;
}

static void test_auto_follows_compressor(void)
{
    CHECK(!fan_at(FRIDGE_FAN_AUTO, 5));
    CHECK(fan_at(FRIDGE_FAN_AUTO, 10));
    CHECK(fan_at(FRIDGE_FAN_AUTO, 999));
    CHECK(!fan_at(FRIDGE_FAN_AUTO, 1000));
}

static void test_off_and_on(void)
{
    CHECK(!fan_at(FRIDGE_FAN_OFF, 500));
    CHECK(fan_at(FRIDGE_FAN_ON, 5));
    CHECK(fan_at(FRIDGE_FAN_ON, 1200));
}

static void test_start_runs_x_from_each_start(void)
{
    CHECK(!fan_at(FRIDGE_FAN_START, 5));
    CHECK(fan_at(FRIDGE_FAN_START, 10));
    CHECK(fan_at(FRIDGE_FAN_START, 309));
    CHECK(!fan_at(FRIDGE_FAN_START, 310));
    CHECK(!fan_at(FRIDGE_FAN_START, 999));
}

static void test_start_outlasts_an_early_stop(void)
{
    fridge_fan_t f;
    fridge_fan_init(&f);
    fridge_fan_cfg_t c = cfg(FRIDGE_FAN_START);
    bool on = false;
    /* Runs from 10 s to 190 s, shorter than the 300 s fan time. */
    for (int t = 0; t <= 250; t++) {
        fridge_fan_in_t in = comp(t >= 10 && t < 190);
        on = fridge_fan_step(&f, &c, S(t), &in);
    }
    CHECK(on);
    for (int t = 251; t <= 310; t++) {
        fridge_fan_in_t in = comp(false);
        on = fridge_fan_step(&f, &c, S(t), &in);
    }
    CHECK(!on);
}

static void test_delay_from_x_until_stop(void)
{
    CHECK(!fan_at(FRIDGE_FAN_DELAY, 10));
    CHECK(!fan_at(FRIDGE_FAN_DELAY, 309));
    CHECK(fan_at(FRIDGE_FAN_DELAY, 310));
    CHECK(fan_at(FRIDGE_FAN_DELAY, 999));
    CHECK(!fan_at(FRIDGE_FAN_DELAY, 1000));
}

static void test_afterrun_adds_x_after_stop(void)
{
    CHECK(!fan_at(FRIDGE_FAN_AFTERRUN, 5));
    CHECK(fan_at(FRIDGE_FAN_AFTERRUN, 500));
    CHECK(fan_at(FRIDGE_FAN_AFTERRUN, 1299));
    CHECK(!fan_at(FRIDGE_FAN_AFTERRUN, 1300));
}

static void test_afteronly_only_after_stop(void)
{
    CHECK(!fan_at(FRIDGE_FAN_AFTERONLY, 5));   /* no stop seen yet */
    CHECK(!fan_at(FRIDGE_FAN_AFTERONLY, 500));
    CHECK(fan_at(FRIDGE_FAN_AFTERONLY, 1000));
    CHECK(fan_at(FRIDGE_FAN_AFTERONLY, 1299));
    CHECK(!fan_at(FRIDGE_FAN_AFTERONLY, 1300));
}

static void test_evap_rule_with_hysteresis(void)
{
    fridge_fan_t f;
    fridge_fan_init(&f);
    fridge_fan_cfg_t c = cfg(FRIDGE_FAN_EVAP);
    fridge_fan_in_t in = comp(false);
    in.evap_valid = true;
    in.evap_k = C0 + 10.0f; /* 2 K colder than the box */
    CHECK(!fridge_fan_step(&f, &c, S(0), &in));
    in.evap_k = C0 + 9.0f; /* 3 K */
    CHECK(fridge_fan_step(&f, &c, S(1), &in));
    in.evap_k = C0 + 9.5f; /* 2.5 K: inside the hysteresis, stays on */
    CHECK(fridge_fan_step(&f, &c, S(2), &in));
    in.evap_k = C0 + 10.1f; /* 1.9 K: below 3 - 1 */
    CHECK(!fridge_fan_step(&f, &c, S(3), &in));
    in.evap_k = C0 - 5.0f;
    in.evap_valid = false; /* no evaporator value: off */
    CHECK(!fridge_fan_step(&f, &c, S(4), &in));
}

static void test_thermostat_stage_falls_back_to_evap(void)
{
    fridge_fan_t f;
    fridge_fan_init(&f);
    fridge_fan_cfg_t c = cfg(FRIDGE_FAN_AFTERRUN);
    fridge_fan_in_t in = comp(true);
    for (int t = 0; t < 100; t++) {
        fridge_fan_step(&f, &c, S(t), &in);
    }
    /* The stage changes: nothing known about the compressor any more. */
    in.known = false;
    in.running = false;
    in.evap_valid = true;
    in.evap_k = C0 + 11.0f; /* 1 K colder: rule off */
    CHECK(!fridge_fan_step(&f, &c, S(100), &in)); /* no after-run from an unseen stop */
    in.evap_k = C0 + 5.0f;
    CHECK(fridge_fan_step(&f, &c, S(101), &in));
    /* Back to the local stage with the compressor off: no stop was seen. */
    in.known = true;
    in.evap_valid = false;
    CHECK(!fridge_fan_step(&f, &c, S(102), &in));
}

static void test_mode_names(void)
{
    CHECK(fridge_fan_mode_parse("afteronly") == FRIDGE_FAN_AFTERONLY);
    CHECK(fridge_fan_mode_parse("evap") == FRIDGE_FAN_EVAP);
    CHECK(fridge_fan_mode_parse("nonsense") == FRIDGE_FAN_AUTO);
    CHECK(fridge_fan_mode_parse(NULL) == FRIDGE_FAN_AUTO);
    CHECK(strcmp(fridge_fan_mode_name(FRIDGE_FAN_DELAY), "delay") == 0);
}

int main(void)
{
    RUN(test_auto_follows_compressor);
    RUN(test_off_and_on);
    RUN(test_start_runs_x_from_each_start);
    RUN(test_start_outlasts_an_early_stop);
    RUN(test_delay_from_x_until_stop);
    RUN(test_afterrun_adds_x_after_stop);
    RUN(test_afteronly_only_after_stop);
    RUN(test_evap_rule_with_hysteresis);
    RUN(test_thermostat_stage_falls_back_to_evap);
    RUN(test_mode_names);
    return check_summary();
}
