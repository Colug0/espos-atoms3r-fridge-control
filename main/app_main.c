/* SPDX-FileCopyrightText: 2026 Thomas Christoffel */
/* SPDX-License-Identifier: Apache-2.0 */
/*
 * espos-atoms3r-fridge-control: application entry. espOS brings up WiFi,
 * the config store and web UI, Signal K, mDNS, logs, core dump, signed OTA
 * and the health watchdog. This firmware adds the AtomS3R's display, button
 * and piezo, the DS18B20 bus, the two relays and the compressor controller.
 */
#include <stdbool.h>

#include "api.h"
#include "app_state.h"
#include "atoms3r_hal/board.h"
#include "atoms3r_hal/io.h"
#include "control.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "espos.h"
#include "espos_cfg_keys.h"
#include "espos_config.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sensors.h"
#include "ui.h"

static const char *TAG = "fridge";

static void log_heap(const char *stage)
{
    const uint32_t internal = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    ESP_LOGI(TAG, "heap %-8s internal %6u free, %6u min; psram %7u free", stage,
             (unsigned)heap_caps_get_free_size(internal), (unsigned)heap_caps_get_minimum_free_size(internal),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
}

/* The ESP32-S3 restarts without deauthenticating, and the boat's MikroTik
 * then keeps the old station and delivers nothing to the device for
 * minutes (seen here after a USB flash, and on espos-din-meter). espOS drops
 * the first association of every boot when wifi.fresh_assoc is on; it is on
 * unless the owner has chosen. Costs about two seconds a boot. */
static esp_err_t default_fresh_assoc(void *arg)
{
    if (!espos_config_is_set(ESPOS_CFG_NS_WIFI, ESPOS_CFG_WIFI_FRESH_ASSOC)) {
        esp_err_t err = espos_config_set_bool(ESPOS_CFG_NS_WIFI, ESPOS_CFG_WIFI_FRESH_ASSOC, true);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "wifi.fresh_assoc not turned on: %s", esp_err_to_name(err));
        }
    }
    return ESP_OK;
}

void app_main(void)
{
    /* First of all: both coils off. A released K1 leaves the compressor to
     * the mechanical thermostat until the controller has a valid value. */
    ESP_ERROR_CHECK(atoms3r_relays_init());
    app_state_init();
    ESP_LOGI(TAG, "pins: K1 %d, K2 %d, 1-Wire %d, piezo %d", ATOMS3R_PIN_K1, ATOMS3R_PIN_K2, ATOMS3R_PIN_ONEWIRE,
             ATOMS3R_PIN_PIEZO);

    espos_start_opts_t opts = ESPOS_START_OPTS_DEFAULT;
    opts.app_name = "fridge-control";
    opts.board = ATOMS3R_BOARD_NAME;
    opts.before_network = default_fresh_assoc;
    ESP_ERROR_CHECK(espos_start(&opts));
    log_heap("espos");

    /* Each part runs without the others: no display still controls, no
     * sensor bus still leaves the thermostat in charge and says so. */
    esp_err_t err = atoms3r_button_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "button: %s", esp_err_to_name(err));
    }
    err = atoms3r_piezo_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "piezo: %s", esp_err_to_name(err));
    }
    err = sensors_start();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "sensors: %s", esp_err_to_name(err));
    }
    ESP_ERROR_CHECK(control_start());
    err = ui_start();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "ui: %s", esp_err_to_name(err));
    }
    err = api_start();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "api: %s", esp_err_to_name(err));
    }
    log_heap("running");

    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(60000));
        log_heap("running");
    }
}
