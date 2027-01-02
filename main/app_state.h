/* SPDX-FileCopyrightText: 2026 Thomas Christoffel */
/* SPDX-License-Identifier: Apache-2.0 */
/*
 * What the tasks hand each other. Each struct has one writer; readers take
 * a copy under the lock and never hold it across anything slow.
 *
 *   sensors task  -> app_sensors_t  -> control task
 *   control task  -> app_status_t   -> UI task
 *   UI task       -> ack request    -> control task
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "fridge_logic/alarms.h"
#include "fridge_logic/controller.h"

typedef enum {
    APP_SENSOR_BOX,
    APP_SENSOR_EVAP_IN,
    APP_SENSOR_EVAP_OUT,
    APP_SENSOR_COUNT,
} app_sensor_role_t;

/* Most DS18B20 the sensors task lists from one bus search. */
#define APP_BUS_MAX 8

typedef struct {
    uint64_t id;        /* ROM id of the role, 0 = none */
    bool assigned;      /* a ROM id is configured (or the box fallback) */
    bool present;       /* found on the bus and opened */
    float value_k;
    int64_t last_ok_ms; /* -1 = never read */
} app_sensor_t;

typedef struct {
    app_sensor_t s[APP_SENSOR_COUNT];
    uint64_t bus[APP_BUS_MAX]; /* every DS18B20 the last search found */
    uint8_t n_bus;
} app_sensors_t;

typedef struct {
    bool box_valid;
    float box_k;
    float setpoint_k;
    fridge_stage_t stage;
    fridge_reason_t reason;
    bool k1_on;
    bool demand;
    bool fan_on;
    int worst_alarm;          /* fridge_alarm_id_t or -1 */
    fridge_level_t worst_level;
    int sounding_alarm;       /* fridge_alarm_id_t or -1 */
    bool bench;               /* relays switched by hand (bench.k1/k2) */
    bool resting;             /* K1 energised for a forced rest after a long run */
    int32_t bench_left_s;     /* until the bench test turns itself off */
    fridge_level_t alarm_level[FRIDGE_ALARM_COUNT];
} app_status_t;

void app_state_init(void);

void app_sensors_put(const app_sensors_t *in);
void app_sensors_get(app_sensors_t *out);

void app_status_put(const app_status_t *in);
void app_status_get(app_status_t *out);

/* The button asks for an acknowledgement; the control task takes it. */
void app_ack_request(void);
bool app_ack_take(void);

/* Milliseconds since boot, monotonic. */
int64_t app_now_ms(void);
