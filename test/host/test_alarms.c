/* SPDX-FileCopyrightText: 2026 Thomas Christoffel */
/* SPDX-License-Identifier: Apache-2.0 */
#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#include "check.h"
#include "fridge_logic/alarms.h"

#define C0 273.15f
#define S(sec) ((int64_t)(sec) * 1000)

static const fridge_alarm_cfg_t CFG = {
    .too_warm_k = C0 + 16.0f,
    .too_warm_s = 1800,
    .too_cold_k = C0 + 6.0f,
    .too_cold_s = 600,
    .long_run_s = 3 * 3600,
    .sensor_s = 60,
};

static fridge_alarm_in_t box(float k)
{
    fridge_alarm_in_t in = {.box_valid = true, .box_k = k, .cooling = false, .evap_fault = false};
    return in;
}

static void run(fridge_alarms_t *a, int from_s, int to_s, const fridge_alarm_in_t *in)
{
    for (int t = from_s; t < to_s; t++) {
        fridge_alarms_step(a, &CFG, S(t), in);
    }
}

static void test_too_warm_after_delay_with_hysteresis(void)
{
    fridge_alarms_t a;
    fridge_alarms_init(&a);
    fridge_alarm_in_t in = box(C0 + 17.0f);
    run(&a, 0, 1800, &in);
    CHECK(a.level[FRIDGE_ALARM_TOO_WARM] == FRIDGE_LEVEL_NORMAL);
    CHECK(fridge_alarms_step(&a, &CFG, S(1800), &in));
    CHECK(a.level[FRIDGE_ALARM_TOO_WARM] == FRIDGE_LEVEL_ALARM);
    /* Just below the limit is not enough to clear it ... */
    in = box(C0 + 15.8f);
    run(&a, 1801, 1900, &in);
    CHECK(a.level[FRIDGE_ALARM_TOO_WARM] == FRIDGE_LEVEL_ALARM);
    /* ... half a kelvin below is. */
    in = box(C0 + 15.5f);
    run(&a, 1900, 1901, &in);
    CHECK(a.level[FRIDGE_ALARM_TOO_WARM] == FRIDGE_LEVEL_NORMAL);
}

static void test_short_warm_spell_is_no_alarm(void)
{
    fridge_alarms_t a;
    fridge_alarms_init(&a);
    fridge_alarm_in_t warm = box(C0 + 17.0f);
    fridge_alarm_in_t ok = box(C0 + 12.0f);
    run(&a, 0, 1700, &warm); /* lid open, groceries in */
    run(&a, 1700, 1701, &ok);
    run(&a, 1701, 3400, &warm);
    CHECK(a.level[FRIDGE_ALARM_TOO_WARM] == FRIDGE_LEVEL_NORMAL);
}

static void test_too_cold(void)
{
    fridge_alarms_t a;
    fridge_alarms_init(&a);
    fridge_alarm_in_t in = box(C0 + 5.0f);
    run(&a, 0, 601, &in);
    CHECK(a.level[FRIDGE_ALARM_TOO_COLD] == FRIDGE_LEVEL_ALARM);
    CHECK(fridge_alarms_sounding(&a) == FRIDGE_ALARM_TOO_COLD);
    in = box(C0 + 6.6f);
    run(&a, 601, 602, &in);
    CHECK(a.level[FRIDGE_ALARM_TOO_COLD] == FRIDGE_LEVEL_NORMAL);
}

static void test_long_run_warns(void)
{
    fridge_alarms_t a;
    fridge_alarms_init(&a);
    fridge_alarm_in_t in = box(C0 + 14.0f);
    in.cooling = true;
    run(&a, 0, 3 * 3600 + 1, &in);
    CHECK(a.level[FRIDGE_ALARM_LONG_RUN] == FRIDGE_LEVEL_WARN);
    in.cooling = false;
    run(&a, 3 * 3600 + 1, 3 * 3600 + 2, &in);
    CHECK(a.level[FRIDGE_ALARM_LONG_RUN] == FRIDGE_LEVEL_NORMAL);
}

static void test_long_run_survives_forced_rest(void)
{
    fridge_alarms_t a;
    fridge_alarms_init(&a);
    fridge_alarm_in_t in = box(C0 + 14.0f);
    /* 1 h cooling, 15 min forced rest, then cooling: the count goes on. */
    in.cooling = true;
    run(&a, 0, 3600, &in);
    in.cooling = false;
    in.resting = true;
    run(&a, 3600, 4500, &in);
    in.cooling = true;
    in.resting = false;
    run(&a, 4500, 3 * 3600, &in);
    CHECK(a.level[FRIDGE_ALARM_LONG_RUN] == FRIDGE_LEVEL_NORMAL);
    run(&a, 3 * 3600, 3 * 3600 + 1, &in);
    CHECK(a.level[FRIDGE_ALARM_LONG_RUN] == FRIDGE_LEVEL_WARN);
    /* A warning stays through a rest ... */
    in.cooling = false;
    in.resting = true;
    run(&a, 3 * 3600 + 1, 3 * 3600 + 901, &in);
    CHECK(a.level[FRIDGE_ALARM_LONG_RUN] == FRIDGE_LEVEL_WARN);
    /* ... and only a normal stop clears it. */
    in.resting = false;
    run(&a, 3 * 3600 + 901, 3 * 3600 + 902, &in);
    CHECK(a.level[FRIDGE_ALARM_LONG_RUN] == FRIDGE_LEVEL_NORMAL);
}

static void test_sensor_alarm_after_grace(void)
{
    fridge_alarms_t a;
    fridge_alarms_init(&a);
    fridge_alarm_in_t in = {.box_valid = false};
    run(&a, 0, 60, &in);
    CHECK(a.level[FRIDGE_ALARM_SENSOR] == FRIDGE_LEVEL_NORMAL);
    run(&a, 60, 61, &in);
    CHECK(a.level[FRIDGE_ALARM_SENSOR] == FRIDGE_LEVEL_ALARM);
    /* An invalid box clears too warm, whatever it was. */
    CHECK(a.level[FRIDGE_ALARM_TOO_WARM] == FRIDGE_LEVEL_NORMAL);
    in = box(C0 + 12.0f);
    run(&a, 61, 62, &in);
    CHECK(a.level[FRIDGE_ALARM_SENSOR] == FRIDGE_LEVEL_NORMAL);
}

static void test_evaporator_fault_warns(void)
{
    fridge_alarms_t a;
    fridge_alarms_init(&a);
    fridge_alarm_in_t in = box(C0 + 12.0f);
    in.evap_fault = true;
    /* Not at the start: the first conversion takes a moment. */
    run(&a, 0, 60, &in);
    CHECK(a.level[FRIDGE_ALARM_SENSOR] == FRIDGE_LEVEL_NORMAL);
    run(&a, 60, 61, &in);
    CHECK(a.level[FRIDGE_ALARM_SENSOR] == FRIDGE_LEVEL_WARN);
    /* A value again clears it at once. */
    in.evap_fault = false;
    run(&a, 61, 62, &in);
    CHECK(a.level[FRIDGE_ALARM_SENSOR] == FRIDGE_LEVEL_NORMAL);
}

static void test_ack_and_resound(void)
{
    fridge_alarms_t a;
    fridge_alarms_init(&a);
    fridge_alarm_in_t in = box(C0 + 12.0f);
    in.evap_fault = true;
    run(&a, 0, 61, &in);
    CHECK(fridge_alarms_sounding(&a) == FRIDGE_ALARM_SENSOR);
    fridge_alarms_ack(&a);
    CHECK(fridge_alarms_sounding(&a) == -1);
    CHECK(fridge_alarms_worst(&a) == FRIDGE_ALARM_SENSOR);
    /* Warn rising to alarm sounds again. */
    in.box_valid = false;
    run(&a, 61, 122, &in);
    CHECK(a.level[FRIDGE_ALARM_SENSOR] == FRIDGE_LEVEL_ALARM);
    CHECK(fridge_alarms_sounding(&a) == FRIDGE_ALARM_SENSOR);
    fridge_alarms_ack(&a);
    /* Cleared and back again sounds again. */
    in = box(C0 + 12.0f);
    run(&a, 122, 123, &in);
    CHECK(fridge_alarms_worst(&a) == -1);
    in.evap_fault = true;
    run(&a, 123, 184, &in);
    CHECK(fridge_alarms_sounding(&a) == FRIDGE_ALARM_SENSOR);
}

static void test_worst_prefers_alarm_over_warn(void)
{
    fridge_alarms_t a;
    fridge_alarms_init(&a);
    fridge_alarm_in_t in = box(C0 + 17.0f);
    in.cooling = true;
    run(&a, 0, 3 * 3600 + 1, &in);
    CHECK(a.level[FRIDGE_ALARM_LONG_RUN] == FRIDGE_LEVEL_WARN);
    CHECK(a.level[FRIDGE_ALARM_TOO_WARM] == FRIDGE_LEVEL_ALARM);
    CHECK(fridge_alarms_worst(&a) == FRIDGE_ALARM_TOO_WARM);
}

static void test_value_valid(void)
{
    const float lo = C0 - 10.0f, hi = C0 + 50.0f;
    CHECK(!fridge_value_valid(S(10), -1, C0, 60, lo, hi));
    CHECK(fridge_value_valid(S(70), S(10), C0 + 4.0f, 60, lo, hi));
    CHECK(!fridge_value_valid(S(71), S(10), C0 + 4.0f, 60, lo, hi));
    CHECK(!fridge_value_valid(S(10), S(10), C0 + 51.0f, 60, lo, hi));
    CHECK(!fridge_value_valid(S(10), S(10), C0 - 11.0f, 60, lo, hi));
    CHECK(fridge_value_valid(S(10), S(10), hi, 60, lo, hi));
    CHECK(!fridge_value_valid(S(10), S(10), NAN, 60, lo, hi));
}

static void test_keys(void)
{
    CHECK(fridge_alarm_key(FRIDGE_ALARM_TOO_WARM)[3] == 'W');
    CHECK(fridge_alarm_key(FRIDGE_ALARM_SENSOR)[0] == 's');
    CHECK(fridge_level_name(FRIDGE_LEVEL_ALARM)[0] == 'a');
    CHECK(fridge_level_name(FRIDGE_LEVEL_NORMAL)[0] == 'n');
}

int main(void)
{
    RUN(test_too_warm_after_delay_with_hysteresis);
    RUN(test_short_warm_spell_is_no_alarm);
    RUN(test_too_cold);
    RUN(test_long_run_warns);
    RUN(test_long_run_survives_forced_rest);
    RUN(test_sensor_alarm_after_grace);
    RUN(test_evaporator_fault_warns);
    RUN(test_ack_and_resound);
    RUN(test_worst_prefers_alarm_over_warn);
    RUN(test_value_valid);
    RUN(test_keys);
    return check_summary();
}
