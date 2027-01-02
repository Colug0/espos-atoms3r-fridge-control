/* SPDX-FileCopyrightText: 2026 Thomas Christoffel */
/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The control task: once a second it reads the sensors, runs the controller
 * and the alarms (components/fridge_logic), switches the relays and reports
 * to Signal K.
 */
#include "control.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "app_state.h"
#include "atoms3r_hal/io.h"
#include "esp_log.h"
#include "espos_cfg_keys.h"
#include "espos_config.h"
#include "espos_sk.h"
#include "espos_sk_delta.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "fridge_logic/alarms.h"
#include "fridge_logic/controller.h"
#include "fridge_logic/fan.h"

static const char *TAG = "control";

#define STEP_MS 1000
#define PUBLISH_MS 10000
/* Notifications go out on every change and again this often, so a server
 * that restarted learns the current state. */
#define NOTIFY_REPEAT_MS 600000

/* A box value outside this range is a sensor fault, not a temperature
 * (plan: -10 to 50 °C). */
#define BOX_MIN_K (273.15f - 10.0f)
#define BOX_MAX_K (273.15f + 50.0f)
/* The evaporator runs well below the box. */
#define EVAP_MIN_K (273.15f - 40.0f)
#define EVAP_MAX_K (273.15f + 60.0f)

#define P_AIR "environment.inside.refrigerator.air.temperature"
#define P_EVAP_IN "electrical.refrigerator.evaporator.inlet.temperature"
#define P_EVAP_OUT "electrical.refrigerator.evaporator.outlet.temperature"
#define P_STAGE "electrical.refrigerator.control.stage"
#define P_REASON "electrical.refrigerator.control.reason"
#define P_ALLOWED "electrical.refrigerator.control.compressorAllowed"
#define P_DEMAND "electrical.refrigerator.control.demand"
#define P_FAN "electrical.refrigerator.control.fan"
#define P_SETPOINT "electrical.refrigerator.control.setpoint"
#define P_NOTIFY "notifications.refrigerator."

typedef struct {
    fridge_ctrl_cfg_t ctrl;
    fridge_alarm_cfg_t alarm;
    uint32_t stale_s;
    fridge_fan_cfg_t fan;
} cfg_t;

static atomic_bool s_reload;
static atomic_bool s_bench_reload;

static void on_config_change(const char *ns, const char *key, void *arg)
{
    if (strcmp(ns, ESPOS_CFG_NS_FRIDGE) == 0) {
        atomic_store(&s_reload, true);
    } else if (strcmp(ns, ESPOS_CFG_NS_BENCH) == 0) {
        atomic_store(&s_bench_reload, true);
    }
}

/* Bench test: the relays by hand, for wiring checks. Never survives a
 * restart and switches itself off after bench.minutes, so a forgotten
 * switch cannot keep the compressor blocked. */
typedef struct {
    bool k1, k2;
    int64_t until_ms;
} bench_t;

/* Set when clearing the stored switches failed: a switch still reading true
 * is a leftover of the expired session, not a new request, and must not
 * take the relays again. Cleared once both switches read false. */
static bool s_bench_stale;

static bool bench_clear(void);

static void bench_load(bench_t *b, int64_t now)
{
    bool was = b->k1 || b->k2;
    b->k1 = false;
    b->k2 = false;
    int32_t minutes = 5;
    espos_config_get_bool(ESPOS_CFG_NS_BENCH, ESPOS_CFG_BENCH_K1, &b->k1);
    espos_config_get_bool(ESPOS_CFG_NS_BENCH, ESPOS_CFG_BENCH_K2, &b->k2);
    espos_config_get_i32(ESPOS_CFG_NS_BENCH, ESPOS_CFG_BENCH_MINUTES, &minutes);
    if (s_bench_stale) {
        if (b->k1 || b->k2) {
            b->k1 = b->k2 = false;
            bench_clear(); /* try again; the switches stay ignored meanwhile */
            return;
        }
        s_bench_stale = false;
    }
    if ((b->k1 || b->k2) && !was) {
        b->until_ms = now + (int64_t)minutes * 60000;
        ESP_LOGW(TAG, "bench test: relays by hand for %d min", (int)minutes);
    } else if (!(b->k1 || b->k2) && was) {
        ESP_LOGI(TAG, "bench test off: relays back to the controller");
    }
}

static bool bench_clear(void)
{
    esp_err_t e1 = espos_config_set_bool(ESPOS_CFG_NS_BENCH, ESPOS_CFG_BENCH_K1, false);
    esp_err_t e2 = espos_config_set_bool(ESPOS_CFG_NS_BENCH, ESPOS_CFG_BENCH_K2, false);
    if (e1 != ESP_OK || e2 != ESP_OK) {
        ESP_LOGE(TAG, "bench test: clearing the switches failed (%s, %s)", esp_err_to_name(e1), esp_err_to_name(e2));
        s_bench_stale = true;
        return false;
    }
    return true;
}

static float get_f(const char *key)
{
    float v = 0;
    espos_config_get_float(ESPOS_CFG_NS_FRIDGE, key, &v);
    return v;
}

static uint32_t get_u(const char *key)
{
    int32_t v = 0;
    espos_config_get_i32(ESPOS_CFG_NS_FRIDGE, key, &v);
    return v > 0 ? (uint32_t)v : 0;
}

static void load_cfg(cfg_t *c)
{
    c->ctrl.setpoint_k = get_f(ESPOS_CFG_FRIDGE_SETPOINT);
    c->ctrl.hyst_on_k = get_f(ESPOS_CFG_FRIDGE_HYST_ON);
    c->ctrl.hyst_off_k = get_f(ESPOS_CFG_FRIDGE_HYST_OFF);
    c->ctrl.min_run_s = get_u(ESPOS_CFG_FRIDGE_MIN_RUN_S);
    c->ctrl.min_pause_s = get_u(ESPOS_CFG_FRIDGE_MIN_PAUSE_S);
    c->ctrl.max_block_s = get_u(ESPOS_CFG_FRIDGE_MAX_BLOCK_S);
    c->ctrl.rest_after_s = get_u(ESPOS_CFG_FRIDGE_REST_AFTER_S);
    c->ctrl.rest_s = get_u(ESPOS_CFG_FRIDGE_REST_S);
    c->alarm.too_warm_k = get_f(ESPOS_CFG_FRIDGE_WARM_TEMP);
    c->ctrl.rest_max_k = c->alarm.too_warm_k; /* no forced rest while too warm */
    c->alarm.too_warm_s = get_u(ESPOS_CFG_FRIDGE_WARM_S);
    c->alarm.too_cold_k = get_f(ESPOS_CFG_FRIDGE_COLD_TEMP);
    c->alarm.too_cold_s = get_u(ESPOS_CFG_FRIDGE_COLD_S);
    c->alarm.long_run_s = get_u(ESPOS_CFG_FRIDGE_LONG_RUN_S);
    c->alarm.sensor_s = get_u(ESPOS_CFG_FRIDGE_SENSOR_S);
    c->stale_s = get_u(ESPOS_CFG_FRIDGE_STALE_S);
    char mode[16] = "auto";
    espos_config_get_str(ESPOS_CFG_NS_FRIDGE, ESPOS_CFG_FRIDGE_FAN_MODE, mode, sizeof(mode), NULL);
    c->fan.mode = fridge_fan_mode_parse(mode);
    c->fan.time_s = get_u(ESPOS_CFG_FRIDGE_FAN_TIME_S);
    c->fan.evap_delta_k = get_f(ESPOS_CFG_FRIDGE_FAN_EVAP_DELTA);
    ESP_LOGI(TAG, "setpoint %.1f °C, +%.1f/-%.1f K, run %u s, pause %u s, block %u s, rest %u s after %u s, fan %s (%u s, %.1f K)",
             (double)(c->ctrl.setpoint_k - 273.15f), (double)c->ctrl.hyst_on_k, (double)c->ctrl.hyst_off_k,
             (unsigned)c->ctrl.min_run_s, (unsigned)c->ctrl.min_pause_s, (unsigned)c->ctrl.max_block_s,
             (unsigned)c->ctrl.rest_s, (unsigned)c->ctrl.rest_after_s,
             fridge_fan_mode_name(c->fan.mode), (unsigned)c->fan.time_s, (double)c->fan.evap_delta_k);
}

static bool sensor_valid(const app_sensor_t *s, int64_t now, uint32_t stale_s, float lo, float hi)
{
    return s->present && fridge_value_valid(now, s->last_ok_ms, s->value_k, stale_s, lo, hi);
}

static void publish_temp(const char *path, bool valid, float k)
{
    if (valid) {
        espos_sk_publish_number(path, k);
    } else {
        espos_sk_publish_json(path, "null");
    }
}

/* The message says what is wrong, or that nothing is: a notification in
 * state normal must not read like a fault. */
static const char *alarm_text(fridge_alarm_id_t id, fridge_level_t level, bool box_valid)
{
    bool ok = level == FRIDGE_LEVEL_NORMAL;
    /* Without a box value "not too warm" or "sensors ok" would claim what
     * nobody measured; until sensor_s raises the alarm, say just that. */
    if (ok && !box_valid && id != FRIDGE_ALARM_LONG_RUN) {
        return "Fridge box temperature unknown";
    }
    switch (id) {
    case FRIDGE_ALARM_TOO_WARM:
        return ok ? "Fridge not too warm" : "Fridge too warm";
    case FRIDGE_ALARM_TOO_COLD:
        return ok ? "Fridge not too cold" : "Fridge too cold";
    case FRIDGE_ALARM_LONG_RUN:
        return ok ? "Fridge compressor takes breaks" : "Fridge compressor running without a break";
    case FRIDGE_ALARM_SENSOR:
        return ok ? "Fridge temperature sensors ok"
               : level == FRIDGE_LEVEL_ALARM ? "Fridge box sensor missing"
                                             : "Fridge evaporator sensor missing";
    case FRIDGE_ALARM_COUNT:
        break;
    }
    return "";
}

static void publish_notification(const fridge_alarms_t *a, fridge_alarm_id_t id, bool box_valid, float box_k)
{
    fridge_level_t l = a->level[id];
    char msg[96];
    if (box_valid) {
        snprintf(msg, sizeof(msg), "%s (box %.1f °C)", alarm_text(id, l, true), (double)(box_k - 273.15f));
    } else {
        snprintf(msg, sizeof(msg), "%s", alarm_text(id, l, false));
    }
    char msg_json[128];
    if (espos_sk_json_string(msg_json, sizeof(msg_json), msg) < 0) {
        return;
    }
    char value[192];
    snprintf(value, sizeof(value), "{\"state\":\"%s\",\"method\":%s,\"message\":%s}", fridge_level_name(l),
             l == FRIDGE_LEVEL_NORMAL ? "[]" : "[\"visual\",\"sound\"]", msg_json);
    char path[64];
    snprintf(path, sizeof(path), P_NOTIFY "%s", fridge_alarm_key(id));
    espos_sk_publish_json(path, value);
}

static void declare_meta(void)
{
    /* Spec paths need none; these are not in the spec. */
    static const struct {
        const char *path;
        const char *meta;
    } m[] = {
        {P_AIR, "{\"units\":\"K\",\"description\":\"Fridge box air, the control sensor\"}"},
        {P_EVAP_IN, "{\"units\":\"K\",\"description\":\"Fridge evaporator at the injection point\"}"},
        {P_EVAP_OUT, "{\"units\":\"K\",\"description\":\"Fridge evaporator end\"}"},
        {P_SETPOINT, "{\"units\":\"K\",\"description\":\"Fridge box air setpoint in use\"}"},
    };
    for (size_t i = 0; i < sizeof(m) / sizeof(m[0]); i++) {
        espos_sk_declare_meta(m[i].path, m[i].meta, PUBLISH_MS);
    }
}

static void control_task(void *arg)
{
    cfg_t cfg;
    load_cfg(&cfg);
    fridge_ctrl_t ctrl;
    fridge_alarms_t alarms;
    int64_t now = app_now_ms();
    fridge_ctrl_init(&ctrl, now);
    fridge_alarms_init(&alarms);
    fridge_fan_t fan_state;
    fridge_fan_init(&fan_state);
    int64_t last_publish = now - PUBLISH_MS;
    int64_t last_notify = now;
    bool prev_k1 = false, prev_fan = false, prev_demand = false;
    fridge_stage_t prev_stage = ctrl.stage;
    fridge_reason_t prev_reason = ctrl.reason;
    bench_t bench = { 0 };
    bool prev_bench = false;
    TickType_t wake = xTaskGetTickCount();

    for (;;) {
        if (atomic_exchange(&s_reload, false)) {
            load_cfg(&cfg);
        }
        now = app_now_ms();
        if (atomic_exchange(&s_bench_reload, false)) {
            bench_load(&bench, now);
        }
        bool bench_on = bench.k1 || bench.k2;
        if (bench_on && now >= bench.until_ms) {
            ESP_LOGW(TAG, "bench test: time is up");
            bench_clear(); /* the change callback reloads it as off */
            bench.k1 = bench.k2 = false;
            bench_on = false;
        }
        if (prev_bench && !bench_on) {
            /* The controller's run and pause timers saw transitions the
             * relay never made. Hand back as at power-on: K1 released,
             * timers from now. */
            fridge_ctrl_init(&ctrl, now);
        }
        app_sensors_t sens;
        app_sensors_get(&sens);
        const app_sensor_t *box = &sens.s[APP_SENSOR_BOX];
        bool box_valid = sensor_valid(box, now, cfg.stale_s, BOX_MIN_K, BOX_MAX_K);
        bool evap_valid[2];
        bool evap_fault = false;
        for (int i = 0; i < 2; i++) {
            const app_sensor_t *s = &sens.s[APP_SENSOR_EVAP_IN + i];
            evap_valid[i] = sensor_valid(s, now, cfg.stale_s, EVAP_MIN_K, EVAP_MAX_K);
            evap_fault |= s->assigned && !evap_valid[i];
        }

        fridge_ctrl_step(&ctrl, &cfg.ctrl, now, box_valid, box->value_k);

        /* What the relays do: the bench test overrides the controller. */
        bool out_k1 = bench_on ? bench.k1 : ctrl.k1_on;
        /* In the local stage K1 released means the compressor runs: the
         * thermostat is set colder than the setpoint. */
        fridge_fan_in_t fan_in = {
            .known = ctrl.stage == FRIDGE_STAGE_LOCAL,
            .running = ctrl.stage == FRIDGE_STAGE_LOCAL && !out_k1,
            .box_valid = box_valid,
            .box_k = box->value_k,
            .evap_valid = evap_valid[1],
            .evap_k = sens.s[APP_SENSOR_EVAP_OUT].value_k,
        };
        bool fan = fridge_fan_step(&fan_state, &cfg.fan, now, &fan_in);
        bool out_fan = bench_on ? bench.k2 : fan;
        atoms3r_relay_set(ATOMS3R_RELAY_K1, out_k1);
        atoms3r_relay_set(ATOMS3R_RELAY_K2, out_fan);

        fridge_alarm_in_t in = {
            .box_valid = box_valid,
            .box_k = box->value_k,
            /* What the relay does: a bench block is no compressor run. */
            .cooling = ctrl.stage == FRIDGE_STAGE_LOCAL && ctrl.demand && !out_k1,
            .resting = !bench_on && ctrl.rest_block,
            .evap_fault = evap_fault,
        };
        bool alarm_changed = fridge_alarms_step(&alarms, &cfg.alarm, now, &in);
        if (app_ack_take()) {
            fridge_alarms_ack(&alarms);
            ESP_LOGI(TAG, "alarms acknowledged");
        }

        bool changed = out_k1 != prev_k1 || out_fan != prev_fan || ctrl.demand != prev_demand ||
                       ctrl.stage != prev_stage || ctrl.reason != prev_reason || bench_on != prev_bench;
        if (changed) {
            ESP_LOGI(TAG, "K1 %s, fan %s, %s: %s (box %s%.1f °C)", out_k1 ? "on (blocked)" : "off (allowed)",
                     out_fan ? "on" : "off", fridge_stage_name(ctrl.stage),
                     bench_on ? "bench test" : fridge_reason_text(ctrl.reason),
                     box_valid ? "" : "invalid, ", (double)(box->value_k - 273.15f));
        }
        if (changed || now - last_publish >= PUBLISH_MS) {
            publish_temp(P_AIR, box_valid, box->value_k);
            if (sens.s[APP_SENSOR_EVAP_IN].assigned) {
                publish_temp(P_EVAP_IN, evap_valid[0], sens.s[APP_SENSOR_EVAP_IN].value_k);
            }
            if (sens.s[APP_SENSOR_EVAP_OUT].assigned) {
                publish_temp(P_EVAP_OUT, evap_valid[1], sens.s[APP_SENSOR_EVAP_OUT].value_k);
            }
            espos_sk_publish_string(P_STAGE, fridge_stage_name(ctrl.stage));
            espos_sk_publish_string(P_REASON,
                                    bench_on ? "bench test: relays switched by hand" : fridge_reason_text(ctrl.reason));
            espos_sk_publish_bool(P_ALLOWED, !out_k1);
            espos_sk_publish_bool(P_DEMAND, ctrl.demand);
            espos_sk_publish_bool(P_FAN, out_fan);
            espos_sk_publish_number(P_SETPOINT, cfg.ctrl.setpoint_k);
            last_publish = now;
        }
        if (alarm_changed || now - last_notify >= NOTIFY_REPEAT_MS) {
            for (int id = 0; id < FRIDGE_ALARM_COUNT; id++) {
                publish_notification(&alarms, (fridge_alarm_id_t)id, box_valid, box->value_k);
            }
            if (alarm_changed) {
                for (int id = 0; id < FRIDGE_ALARM_COUNT; id++) {
                    if (alarms.level[id] != FRIDGE_LEVEL_NORMAL) {
                        ESP_LOGW(TAG, "%s: %s", fridge_alarm_key((fridge_alarm_id_t)id),
                                 fridge_level_name(alarms.level[id]));
                    }
                }
            }
            last_notify = now;
        }
        prev_k1 = out_k1;
        prev_fan = out_fan;
        prev_demand = ctrl.demand;
        prev_stage = ctrl.stage;
        prev_reason = ctrl.reason;
        prev_bench = bench_on;

        int worst = fridge_alarms_worst(&alarms);
        app_status_t st = {
            .box_valid = box_valid,
            .box_k = box->value_k,
            .setpoint_k = cfg.ctrl.setpoint_k,
            .stage = ctrl.stage,
            .reason = ctrl.reason,
            .k1_on = out_k1,
            .demand = ctrl.demand,
            .fan_on = out_fan,
            .worst_alarm = worst,
            .worst_level = worst >= 0 ? alarms.level[worst] : FRIDGE_LEVEL_NORMAL,
            .sounding_alarm = fridge_alarms_sounding(&alarms),
            .bench = bench_on,
            .resting = !bench_on && ctrl.rest_block,
            .bench_left_s = bench_on ? (int32_t)((bench.until_ms - now + 999) / 1000) : 0,
        };
        for (int id = 0; id < FRIDGE_ALARM_COUNT; id++) {
            st.alarm_level[id] = alarms.level[id];
        }
        app_status_put(&st);
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(STEP_MS));
    }
}

esp_err_t control_start(void)
{
    bench_clear(); /* a bench switch left on before a restart stays off */
    esp_err_t err = espos_config_subscribe(on_config_change, NULL);
    if (err != ESP_OK) {
        return err;
    }
    declare_meta();
    return xTaskCreate(control_task, "fridge_ctrl", 4096, NULL, 6, NULL) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}
