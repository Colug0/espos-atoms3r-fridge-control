/* SPDX-FileCopyrightText: 2026 Thomas Christoffel */
/* SPDX-License-Identifier: Apache-2.0 */
#include "atoms3r_hal/io.h"

#include "atoms3r_hal/board.h"
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "esp_check.h"
#include "sdkconfig.h"

static const char *TAG = "io";

#if CONFIG_FRIDGE_RELAY_ACTIVE_LOW
#define RELAY_LEVEL(on) ((on) ? 0 : 1)
#else
#define RELAY_LEVEL(on) ((on) ? 1 : 0)
#endif

#define PIEZO_TIMER LEDC_TIMER_0
#define PIEZO_CHANNEL LEDC_CHANNEL_0
/* 10 bits on the APB clock reach every note RTTTL plays (about 130 Hz to
 * 8 kHz); half the period high is the loudest a passive piezo gets. */
#define PIEZO_RES LEDC_TIMER_10_BIT
#define PIEZO_DUTY_ON 512

static int relay_pin(atoms3r_relay_t r)
{
    return r == ATOMS3R_RELAY_K1 ? ATOMS3R_PIN_K1 : ATOMS3R_PIN_K2;
}

esp_err_t atoms3r_relays_init(void)
{
    /* Level first, then direction: the pin never drives the coil on. */
    for (int r = ATOMS3R_RELAY_K1; r <= ATOMS3R_RELAY_K2; r++) {
        int pin = relay_pin((atoms3r_relay_t)r);
        ESP_RETURN_ON_ERROR(gpio_set_level(pin, RELAY_LEVEL(false)), TAG, "relay level");
        gpio_config_t cfg = {
            .pin_bit_mask = 1ULL << pin,
            .mode = GPIO_MODE_OUTPUT,
        };
        ESP_RETURN_ON_ERROR(gpio_config(&cfg), TAG, "relay pin %d", pin);
        ESP_RETURN_ON_ERROR(gpio_set_level(pin, RELAY_LEVEL(false)), TAG, "relay level");
    }
    return ESP_OK;
}

void atoms3r_relay_set(atoms3r_relay_t r, bool on)
{
    gpio_set_level(relay_pin(r), RELAY_LEVEL(on));
}

esp_err_t atoms3r_button_init(void)
{
    gpio_config_t cfg = {
        .pin_bit_mask = 1ULL << ATOMS3R_PIN_BUTTON,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    return gpio_config(&cfg);
}

bool atoms3r_button_pressed(void)
{
    return gpio_get_level(ATOMS3R_PIN_BUTTON) == 0;
}

esp_err_t atoms3r_piezo_init(void)
{
#if CONFIG_FRIDGE_PIEZO_ACTIVE
    /* An active buzzer: on or off, its own pitch. */
    gpio_config_t io = {
        .pin_bit_mask = 1ULL << ATOMS3R_PIN_PIEZO,
        .mode = GPIO_MODE_OUTPUT,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&io), TAG, "buzzer pin");
    /* Full drive (about 40 mA): an active buzzer draws 20-30 mA, more than
     * the default drive is specified for. */
    ESP_RETURN_ON_ERROR(gpio_set_drive_capability(ATOMS3R_PIN_PIEZO, GPIO_DRIVE_CAP_3), TAG, "buzzer drive");
    return gpio_set_level(ATOMS3R_PIN_PIEZO, 0);
#else
    ledc_timer_config_t timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = PIEZO_RES,
        .timer_num = PIEZO_TIMER,
        .freq_hz = 1000,
        .clk_cfg = LEDC_USE_APB_CLK,
    };
    ESP_RETURN_ON_ERROR(ledc_timer_config(&timer), TAG, "piezo timer");
    ledc_channel_config_t ch = {
        .gpio_num = ATOMS3R_PIN_PIEZO,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = PIEZO_CHANNEL,
        .timer_sel = PIEZO_TIMER,
        .duty = 0,
    };
    return ledc_channel_config(&ch);
#endif
}

void atoms3r_piezo_tone(uint16_t hz)
{
    static uint16_t s_hz;
    if (hz == s_hz) {
        return;
    }
    s_hz = hz;
#if CONFIG_FRIDGE_PIEZO_ACTIVE
    gpio_set_level(ATOMS3R_PIN_PIEZO, hz ? 1 : 0);
#else
    if (hz) {
        ledc_set_freq(LEDC_LOW_SPEED_MODE, PIEZO_TIMER, hz);
    }
    ledc_set_duty(LEDC_LOW_SPEED_MODE, PIEZO_CHANNEL, hz ? PIEZO_DUTY_ON : 0);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, PIEZO_CHANNEL);
#endif
}
