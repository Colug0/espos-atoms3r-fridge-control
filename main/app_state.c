/* SPDX-FileCopyrightText: 2026 Thomas Christoffel */
/* SPDX-License-Identifier: Apache-2.0 */
#include "app_state.h"

#include <stdatomic.h>

#include "esp_timer.h"
#include "freertos/FreeRTOS.h"

/* The structs are a few dozen bytes: a spinlock around a copy is cheaper
 * than a mutex and safe from any task. */
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static app_sensors_t s_sensors;
static app_status_t s_status;
static atomic_bool s_ack;

void app_state_init(void)
{
    for (int i = 0; i < APP_SENSOR_COUNT; i++) {
        s_sensors.s[i].last_ok_ms = -1;
    }
    s_status.stage = FRIDGE_STAGE_THERMOSTAT;
    s_status.worst_alarm = -1;
    s_status.sounding_alarm = -1;
}

void app_sensors_put(const app_sensors_t *in)
{
    portENTER_CRITICAL(&s_lock);
    s_sensors = *in;
    portEXIT_CRITICAL(&s_lock);
}

void app_sensors_get(app_sensors_t *out)
{
    portENTER_CRITICAL(&s_lock);
    *out = s_sensors;
    portEXIT_CRITICAL(&s_lock);
}

void app_status_put(const app_status_t *in)
{
    portENTER_CRITICAL(&s_lock);
    s_status = *in;
    portEXIT_CRITICAL(&s_lock);
}

void app_status_get(app_status_t *out)
{
    portENTER_CRITICAL(&s_lock);
    *out = s_status;
    portEXIT_CRITICAL(&s_lock);
}

void app_ack_request(void)
{
    atomic_store(&s_ack, true);
}

bool app_ack_take(void)
{
    return atomic_exchange(&s_ack, false);
}

int64_t app_now_ms(void)
{
    return esp_timer_get_time() / 1000;
}
