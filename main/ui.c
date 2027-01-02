/* SPDX-FileCopyrightText: 2026 Thomas Christoffel */
/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The UI task owns LVGL, the button and the piezo. Nothing else calls into
 * LVGL, so it needs no lock. Every 10 ms it steps the tune, polls the
 * button and lets LVGL run; four times a second it redraws from the status
 * the control task left.
 *
 * Screen (128 x 128): setpoint or "THERMOSTAT" at the top, the box
 * temperature large in the middle, the compressor state under it, the worst
 * alarm on a coloured bar at the bottom.
 */
#include "ui.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_state.h"
#include "atoms3r_hal/board.h"
#include "atoms3r_hal/display.h"
#include "atoms3r_hal/io.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "espos_cfg_keys.h"
#include "espos_config.h"
#include "espos_tone.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lvgl.h"

static const char *TAG = "ui";

#define TICK_MS 10
#define REDRAW_MS 250
/* A whole-screen repaint now and then heals any pixel a disturbed SPI
 * transfer left behind: the labels only repaint their own areas. */
#define FULL_REFRESH_MS 60000
#define DEBOUNCE_TICKS 3
/* A quarter screen per flush, two buffers: 8 KB each of internal DMA RAM. */
#define BUF_PIXELS (ATOMS3R_LCD_W * ATOMS3R_LCD_H / 4)
#define MAX_TONES 8
#define TONES_JSON_MAX 2000
#define BACKLIGHT 160

static lv_display_t *s_disp;
static lv_obj_t *s_top;
static lv_obj_t *s_temp;
static lv_obj_t *s_unit;
static lv_obj_t *s_state;
static lv_obj_t *s_bar;
static lv_obj_t *s_bar_text;

static espos_tone_t s_tones[MAX_TONES];
static size_t s_n_tones;
static espos_tone_player_t s_player;
static atomic_bool s_reload_tones;
static atomic_bool s_bench_tone;
/* False when the panel failed: alarms still sound and the button still
 * acknowledges them. */
static bool s_panel_up;

static uint32_t tick_ms(void)
{
    return (uint32_t)app_now_ms();
}

/* From the SPI interrupt. */
static void flush_done(void *ctx)
{
    lv_display_flush_ready((lv_display_t *)ctx);
}

static void flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px)
{
    int w = lv_area_get_width(area);
    int h = lv_area_get_height(area);
    /* LVGL renders little-endian RGB565; the panel takes it big-endian. */
    lv_draw_sw_rgb565_swap(px, (uint32_t)(w * h));
    atoms3r_display_flush(area->x1, area->y1, w, h, px);
}

/* lv_label_set_text invalidates even when nothing changed. */
static void set_text(lv_obj_t *l, const char *text)
{
    if (strcmp(lv_label_get_text(l), text) != 0) {
        lv_label_set_text(l, text);
    }
}

static lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font, lv_color_t color)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, color, 0);
    lv_label_set_text(l, "");
    return l;
}

static void build_screen(void)
{
    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_set_scrollbar_mode(scr, LV_SCROLLBAR_MODE_OFF);

    s_top = label(scr, &lv_font_montserrat_14, lv_color_hex(0xA0A0A0));
    lv_obj_align(s_top, LV_ALIGN_TOP_MID, 0, 4);

    s_temp = label(scr, &lv_font_montserrat_40, lv_color_white());
    lv_obj_align(s_temp, LV_ALIGN_CENTER, 0, -12);
    lv_label_set_text(s_temp, "--.-");

    s_unit = label(scr, &lv_font_montserrat_14, lv_color_hex(0xA0A0A0));
    lv_obj_align(s_unit, LV_ALIGN_CENTER, 0, 16);
    lv_label_set_text(s_unit, "\xC2\xB0" "C");

    s_state = label(scr, &lv_font_montserrat_14, lv_color_hex(0xA0A0A0));
    lv_obj_align(s_state, LV_ALIGN_CENTER, 0, 34);

    s_bar = lv_obj_create(scr);
    lv_obj_remove_style_all(s_bar);
    lv_obj_set_size(s_bar, ATOMS3R_LCD_W, 22);
    lv_obj_align(s_bar, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_bg_opa(s_bar, LV_OPA_COVER, 0);
    lv_obj_set_hidden(s_bar, true);
    s_bar_text = label(s_bar, &lv_font_montserrat_14, lv_color_white());
    lv_obj_center(s_bar_text);
}

static const char *alarm_label(int id)
{
    switch (id) {
    case FRIDGE_ALARM_TOO_WARM:
        return "TOO WARM";
    case FRIDGE_ALARM_TOO_COLD:
        return "TOO COLD";
    case FRIDGE_ALARM_LONG_RUN:
        return "LONG RUN";
    case FRIDGE_ALARM_SENSOR:
        return "SENSOR";
    }
    return "";
}

static void redraw(const app_status_t *st)
{
    static int shown_stage = -1;
    static int shown_level = -1;
    char buf[24];
    /* What the top line says: 0 local, 1 thermostat, 2 bench test. */
    int mode = st->bench ? 2 : st->stage == FRIDGE_STAGE_LOCAL ? 0 : 1;
    static const uint32_t mode_color[] = { 0xA0A0A0, 0xFFB000, 0xFF40FF };
    if (mode == 2) {
        snprintf(buf, sizeof(buf), "BENCH TEST");
    } else if (mode == 0) {
        snprintf(buf, sizeof(buf), "SET %.1f\xC2\xB0", (double)(st->setpoint_k - 273.15f));
    } else {
        snprintf(buf, sizeof(buf), "THERMOSTAT");
    }
    if (mode != shown_stage) {
        shown_stage = mode;
        lv_obj_set_style_text_color(s_top, lv_color_hex(mode_color[mode]), 0);
    }
    set_text(s_top, buf);

    if (st->box_valid) {
        snprintf(buf, sizeof(buf), "%.1f", (double)(st->box_k - 273.15f));
    } else {
        snprintf(buf, sizeof(buf), "--.-");
    }
    set_text(s_temp, buf);

    /* A forced rest is planned, not a fault: its own word. */
    set_text(s_state, !st->k1_on    ? LV_SYMBOL_PLAY " allowed"
                      : st->resting ? LV_SYMBOL_REFRESH " resting"
                                    : LV_SYMBOL_PAUSE " blocked");

    if (st->worst_alarm < 0) {
        lv_obj_set_hidden(s_bar, true);
        shown_level = -1;
    } else {
        lv_obj_set_hidden(s_bar, false);
        if ((int)st->worst_level != shown_level) {
            shown_level = (int)st->worst_level;
            lv_color_t c = st->worst_level == FRIDGE_LEVEL_ALARM ? lv_color_hex(0xC00000) : lv_color_hex(0xB07000);
            lv_obj_set_style_bg_color(s_bar, c, 0);
        }
        set_text(s_bar_text, alarm_label(st->worst_alarm));
    }
}

static void on_config_change(const char *ns, const char *key, void *arg)
{
    if (strcmp(ns, ESPOS_CFG_NS_SOUND) == 0) {
        atomic_store(&s_reload_tones, true);
    } else if (strcmp(ns, ESPOS_CFG_NS_BENCH) == 0 && strcmp(key, ESPOS_CFG_BENCH_TONE) == 0) {
        atomic_store(&s_bench_tone, true);
    }
}

static void reload_tones(void)
{
    char *json = malloc(TONES_JSON_MAX);
    if (!json) {
        return;
    }
    json[0] = '\0';
    espos_config_get_str(ESPOS_CFG_NS_SOUND, ESPOS_CFG_SOUND_TONES, json, TONES_JSON_MAX, NULL);
    s_n_tones = espos_tone_library_parse(json, s_tones, MAX_TONES);
    free(json);
    ESP_LOGI(TAG, "%u tune(s)", (unsigned)s_n_tones);
}

/* `now` must be the loop's own tick: a start later than the next step's
 * clock reads as a pass that already ended, and the tune never sounds. */
static void play(const char *name, uint32_t now)
{
    int i = espos_tone_library_find(s_tones, s_n_tones, name);
    if (i >= 0) {
        espos_tone_player_start(&s_player, &s_tones[i], now);
    }
}

static void ui_task(void *arg)
{
    bool pressed = false;
    int stable = 0;
    int last_sounding = -1;
    uint32_t last_play = 0;
    uint32_t last_redraw = 0;
    uint32_t last_full = tick_ms();
    bool lit = false;

    reload_tones();
    bool boot_tone = true;
    espos_config_get_bool(ESPOS_CFG_NS_SOUND, ESPOS_CFG_SOUND_BOOT_TONE, &boot_tone);
    if (boot_tone) {
        play("boot", tick_ms());
    }

    for (;;) {
        uint32_t now = tick_ms();
        if (atomic_exchange(&s_reload_tones, false)) {
            reload_tones();
        }
        if (atomic_exchange(&s_bench_tone, false)) {
            char name[32] = "";
            espos_config_get_str(ESPOS_CFG_NS_BENCH, ESPOS_CFG_BENCH_TONE, name, sizeof(name), NULL);
            if (name[0]) {
                ESP_LOGI(TAG, "bench test: playing '%s'", name);
                play(name, now);
                /* Consumed: saving the same name again plays it again. */
                espos_config_set_str(ESPOS_CFG_NS_BENCH, ESPOS_CFG_BENCH_TONE, "");
            }
        }

        bool down = atoms3r_button_pressed();
        stable = down == pressed ? 0 : stable + 1;
        if (stable >= DEBOUNCE_TICKS) {
            pressed = down;
            stable = 0;
            if (pressed) {
                app_ack_request();
                espos_tone_player_stop(&s_player);
            }
        }

        if (now - last_redraw >= REDRAW_MS) {
            app_status_t st;
            app_status_get(&st);
            if (s_panel_up) {
                redraw(&st);
                if (now - last_full >= FULL_REFRESH_MS) {
                    lv_obj_invalidate(lv_screen_active());
                    last_full = now;
                }
            }
            last_redraw = now;

            int32_t repeat_s = 20;
            espos_config_get_i32(ESPOS_CFG_NS_SOUND, ESPOS_CFG_SOUND_REPEAT_S, &repeat_s);
            if (st.sounding_alarm >= 0 &&
                (st.sounding_alarm != last_sounding || now - last_play >= (uint32_t)repeat_s * 1000)) {
                play(fridge_alarm_key((fridge_alarm_id_t)st.sounding_alarm), now);
                last_play = now;
            } else if (st.sounding_alarm < 0 && last_sounding >= 0) {
                espos_tone_player_stop(&s_player);
            }
            last_sounding = st.sounding_alarm;
        }

        uint16_t hz = 0;
        if (!espos_tone_player_step(&s_player, now, &hz)) {
            hz = 0;
        }
        atoms3r_piezo_tone(hz);

        if (s_panel_up) {
            lv_timer_handler();
        }
        if (s_panel_up && !lit) {
            /* After the first frame, so the panel never shows RAM noise. */
            atoms3r_backlight_set(BACKLIGHT);
            lit = true;
            ESP_LOGI(TAG, "first frame at %u ms, backlight on", (unsigned)now);
        }
        vTaskDelay(pdMS_TO_TICKS(TICK_MS));
    }
}

static esp_err_t panel_start(void)
{
    lv_init();
    lv_tick_set_cb(tick_ms);
    s_disp = lv_display_create(ATOMS3R_LCD_W, ATOMS3R_LCD_H);
    if (!s_disp) {
        return ESP_ERR_NO_MEM;
    }
    lv_display_set_color_format(s_disp, LV_COLOR_FORMAT_RGB565);
    size_t bytes = BUF_PIXELS * 2;
    void *b1 = heap_caps_malloc(bytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    void *b2 = heap_caps_malloc(bytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (!b1 || !b2) {
        free(b1);
        free(b2);
        return ESP_ERR_NO_MEM;
    }
    lv_display_set_buffers(s_disp, b1, b2, bytes, LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(s_disp, flush_cb);

    esp_err_t err = atoms3r_display_init(flush_done, s_disp);
    if (err != ESP_OK) {
        return err;
    }
    build_screen();
    return ESP_OK;
}

esp_err_t ui_start(void)
{
    esp_err_t err = panel_start();
    s_panel_up = err == ESP_OK;
    if (!s_panel_up) {
        ESP_LOGE(TAG, "display: %s, running without it", esp_err_to_name(err));
    }
    /* Without the subscription edited tunes apply after a restart; the
     * alarms must sound regardless. */
    err = espos_config_subscribe(on_config_change, NULL);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "config subscription: %s", esp_err_to_name(err));
    }
    return xTaskCreate(ui_task, "fridge_ui", 6144, NULL, 4, NULL) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}
