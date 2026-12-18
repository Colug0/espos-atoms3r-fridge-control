/* SPDX-FileCopyrightText: 2026 Thomas Christoffel */
/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The DS18B20s on the 1-Wire bus, addressed by ROM id from the config, never
 * by the order they answer in. One task: convert all, wait, read each.
 */
#include "sensors.h"

#include <inttypes.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "app_state.h"
#include "atoms3r_hal/board.h"
#include "esp_log.h"
#include "espos_cfg_keys.h"
#include "espos_config.h"
#include "driver/gpio.h"
#include "espos_onewire.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "sensors";

#define MAX_ON_BUS 8
/* 11 bits: 0.125 K in 375 ms. The control band is 2 K wide. */
#define RESOLUTION_BITS 11
#define PERIOD_MS 5000
/* The bus is searched again this often while a role is missing or empty,
 * so a sensor plugged in later is found without a restart. */
#define RESCAN_MS 60000
/* With every role present: still search now and then, so a sensor
 * plugged in or pulled without a role shows in the bus list. */
#define INVENTORY_MS 300000
/* Failed conversions in a row before the bus is closed and opened again. */
#define BUS_FAILS_REOPEN 3

static const char *const ROLE_NAME[APP_SENSOR_COUNT] = {"box", "evaporator inlet", "evaporator outlet"};
static const char *const ROLE_KEY[APP_SENSOR_COUNT] = {
    ESPOS_CFG_FRIDGE_BOX_ID,
    ESPOS_CFG_FRIDGE_EVAP_IN_ID,
    ESPOS_CFG_FRIDGE_EVAP_OUT_ID,
};

static espos_onewire_bus_handle_t s_bus;
static uint64_t s_found[MAX_ON_BUS];
static size_t s_n_found;
static uint64_t s_want[APP_SENSOR_COUNT];
static espos_ds18b20_handle_t s_dev[APP_SENSOR_COUNT];
static app_sensors_t s_out;
static atomic_bool s_remap;
/* The ROM each role read its last sample from: a value never moves to
 * another sensor. */
static uint64_t s_sample_id[APP_SENSOR_COUNT];
/* True after a bus error: the RMT channel can stay disabled after a failed
 * transfer, and only closing and opening the bus brings it back. */
static bool s_bus_bad;
static bool s_first_done;
static int s_bus_fails;

static void on_config_change(const char *ns, const char *key, void *arg)
{
    if (strcmp(ns, ESPOS_CFG_NS_FRIDGE) == 0 &&
        (strcmp(key, ESPOS_CFG_FRIDGE_BOX_ID) == 0 || strcmp(key, ESPOS_CFG_FRIDGE_EVAP_IN_ID) == 0 ||
         strcmp(key, ESPOS_CFG_FRIDGE_EVAP_OUT_ID) == 0)) {
        atomic_store(&s_remap, true);
    }
}

static uint64_t read_id(const char *key)
{
    char buf[17] = "";
    espos_config_get_str(ESPOS_CFG_NS_FRIDGE, key, buf, sizeof(buf), NULL);
    if (strlen(buf) != 16) {
        return 0;
    }
    char *end = NULL;
    uint64_t v = strtoull(buf, &end, 16);
    return (end && *end == '\0') ? v : 0;
}

static void close_all(void);

static esp_err_t bus_open(void)
{
    esp_err_t err = espos_onewire_open(ATOMS3R_PIN_ONEWIRE, &s_bus);
    if (err != ESP_OK) {
        s_bus = NULL;
        return err;
    }
    /* espOS does not set the driver's en_pull_up; the internal pull-up keeps
     * a short bus working until the external 4.7 kOhm is fitted. */
    gpio_pullup_en(ATOMS3R_PIN_ONEWIRE);
    return ESP_OK;
}

static void bus_reopen(void)
{
    close_all();
    if (s_bus) {
        espos_onewire_close(s_bus);
        s_bus = NULL;
    }
    esp_err_t err = bus_open();
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "bus reopened after an error");
        s_bus_bad = false;
    } else {
        ESP_LOGW(TAG, "bus reopen: %s", esp_err_to_name(err));
    }
    s_bus_fails = 0;
}

/* Returns true when the set of ids on the bus changed. */
static bool search(void)
{
    uint64_t before[MAX_ON_BUS];
    size_t n_before = s_n_found;
    memcpy(before, s_found, sizeof(before));

    size_t n = 0;
    uint64_t found[MAX_ON_BUS];
    esp_err_t err = s_bus ? espos_onewire_search(s_bus, found, MAX_ON_BUS, &n) : ESP_ERR_INVALID_STATE;
    if (err != ESP_OK) {
        /* A failed search is no inventory, not proof of an empty bus: keep
         * the sensors that are mapped and reading. It leaves the channel in
         * a state only a reopen clears. */
        ESP_LOGD(TAG, "search: %s", esp_err_to_name(err));
        s_bus_bad = true;
        if (!s_first_done) {
            ESP_LOGI(TAG, "0 DS18B20 on the bus");
            s_first_done = true;
        }
        return false;
    }
    memcpy(s_found, found, n * sizeof(uint64_t));
    s_n_found = n;
    _Static_assert(APP_BUS_MAX >= MAX_ON_BUS, "the bus list must hold a whole search");
    memcpy(s_out.bus, found, n * sizeof(uint64_t));
    s_out.n_bus = (uint8_t)n;
    /* The first search always reports. */
    bool changed = !s_first_done || n != n_before || memcmp(before, s_found, n * sizeof(uint64_t)) != 0;
    s_first_done = true;
    if (changed) {
        ESP_LOGI(TAG, "%u DS18B20 on the bus", (unsigned)s_n_found);
        for (size_t i = 0; i < s_n_found; i++) {
            ESP_LOGI(TAG, "  %016" PRIx64, s_found[i]);
        }
    }
    return changed;
}

static bool on_bus(uint64_t id)
{
    for (size_t i = 0; i < s_n_found; i++) {
        if (s_found[i] == id) {
            return true;
        }
    }
    return false;
}

static void close_all(void)
{
    for (int r = 0; r < APP_SENSOR_COUNT; r++) {
        if (s_dev[r]) {
            espos_ds18b20_close(s_dev[r]);
            s_dev[r] = NULL;
        }
        s_out.s[r].present = false;
    }
}

/* Reads the ids, falls back to the single sensor for the box, and opens
 * whatever of it is on the bus. */
static void map_roles(void)
{
    close_all();
    bool any = false;
    for (int r = 0; r < APP_SENSOR_COUNT; r++) {
        s_want[r] = read_id(ROLE_KEY[r]);
        any |= s_want[r] != 0;
    }
    /* A bench setup with one sensor and nothing configured: that sensor is
     * the box. With two or more, guessing would be the bug the ROM ids are
     * there to prevent. */
    if (!any && s_n_found == 1) {
        s_want[APP_SENSOR_BOX] = s_found[0];
        ESP_LOGI(TAG, "no ids configured: the only sensor is the box");
    }
    for (int r = 0; r < APP_SENSOR_COUNT; r++) {
        app_sensor_t *o = &s_out.s[r];
        o->id = s_want[r];
        o->assigned = s_want[r] != 0;
        /* A new id (or none): the last sample belongs to another sensor. */
        if (s_sample_id[r] != s_want[r]) {
            o->last_ok_ms = -1;
            s_sample_id[r] = s_want[r];
        }
        if (!o->assigned) {
            continue;
        }
        if (!on_bus(s_want[r])) {
            ESP_LOGW(TAG, "%s sensor %016" PRIx64 " not on the bus", ROLE_NAME[r], s_want[r]);
            continue;
        }
        esp_err_t err = espos_ds18b20_open(s_bus, s_want[r], &s_dev[r]);
        if (err == ESP_OK) {
            espos_ds18b20_set_resolution(s_dev[r], RESOLUTION_BITS);
            o->present = true;
            ESP_LOGI(TAG, "%s sensor %016" PRIx64, ROLE_NAME[r], s_want[r]);
        } else {
            s_dev[r] = NULL;
            ESP_LOGW(TAG, "%s sensor %016" PRIx64 ": %s", ROLE_NAME[r], s_want[r], esp_err_to_name(err));
        }
    }
}

/* A role whose sensor is on the bus but did not open (out of memory, say):
 * map again even though the ids on the bus stayed the same. */
static bool unopened_on_bus(void)
{
    for (int r = 0; r < APP_SENSOR_COUNT; r++) {
        if (s_want[r] && !s_dev[r] && on_bus(s_want[r])) {
            return true;
        }
    }
    return false;
}

/* Worth searching again: a configured sensor is missing, or a role has no
 * sensor yet and a newly plugged one could show its id in the log. */
static bool want_rescan(void)
{
    for (int r = 0; r < APP_SENSOR_COUNT; r++) {
        if (!s_out.s[r].present) {
            return true;
        }
    }
    return false;
}

static void sensors_task(void *arg)
{
    search();
    map_roles();
    app_sensors_put(&s_out);
    int64_t last_scan = app_now_ms();

    for (;;) {
        int64_t now = app_now_ms();
        bool remap = atomic_exchange(&s_remap, false);
        int64_t every = want_rescan() || s_bus_bad ? RESCAN_MS : INVENTORY_MS;
        if (remap || now - last_scan >= every) {
            bool reopened = false;
            if (s_bus_bad || !s_bus) {
                bus_reopen();
                reopened = true;
            }
            /* Reopening closed every sensor: map again even if the ids
             * stayed the same. */
            bool changed = search();
            if (changed || remap || reopened || unopened_on_bus()) {
                map_roles();
            }
            last_scan = now;
        }

        if (!s_bus) {
            app_sensors_put(&s_out);
            vTaskDelay(pdMS_TO_TICKS(PERIOD_MS));
            continue;
        }
        if (espos_onewire_convert_all(s_bus) != ESP_OK) {
            if (++s_bus_fails >= BUS_FAILS_REOPEN && !s_bus_bad) {
                ESP_LOGW(TAG, "%d conversions failed: reopening the bus", s_bus_fails);
                s_bus_bad = true;
                /* The next rescan reopens; make it the next pass. */
                last_scan = now - RESCAN_MS;
            }
        } else {
            s_bus_fails = 0;
            vTaskDelay(pdMS_TO_TICKS(espos_ds18b20_convert_ms(RESOLUTION_BITS) + 20));
            for (int r = 0; r < APP_SENSOR_COUNT; r++) {
                if (!s_dev[r]) {
                    continue;
                }
                float k;
                esp_err_t err = espos_ds18b20_read_kelvin(s_dev[r], &k);
                if (err == ESP_OK) {
                    s_out.s[r].value_k = k;
                    s_out.s[r].last_ok_ms = app_now_ms();
                } else {
                    ESP_LOGD(TAG, "%s: %s", ROLE_NAME[r], esp_err_to_name(err));
                }
            }
        }
        app_sensors_put(&s_out);
        vTaskDelay(pdMS_TO_TICKS(PERIOD_MS));
    }
}

esp_err_t sensors_start(void)
{
    for (int r = 0; r < APP_SENSOR_COUNT; r++) {
        s_out.s[r].last_ok_ms = -1;
    }
    esp_err_t err = bus_open();
    if (err != ESP_OK) {
        return err;
    }
    err = espos_config_subscribe(on_config_change, NULL);
    if (err != ESP_OK) {
        return err;
    }
    return xTaskCreate(sensors_task, "fridge_sens", 4096, NULL, 5, NULL) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}
