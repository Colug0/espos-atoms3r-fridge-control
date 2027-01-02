/* SPDX-FileCopyrightText: 2026 Thomas Christoffel */
/* SPDX-License-Identifier: Apache-2.0 */
/*
 * GET /api/v1/app/status: everything the hardware page shows, in one JSON
 * object. Paths under /api/v1/app/ belong to the firmware; espOS never uses
 * them. The relays are switched through the bench settings (PUT
 * /api/v1/config), so the page needs no endpoint that writes.
 *
 * The handler runs on the HTTP server task: it copies the shared state
 * under its locks and formats, nothing that waits.
 */
#include "api.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

#include "app_state.h"
#include "esp_heap_caps.h"
#include "espos_httpd.h"
#include "fridge_logic/alarms.h"
#include "fridge_logic/controller.h"

#define JSON_MAX 1536

static const char *const ROLE_KEY[APP_SENSOR_COUNT] = {"box", "evapIn", "evapOut"};

/* Appends to buf at *len; stops quietly when full (the reply is then cut
 * short and invalid, which JSON_MAX is sized never to reach). */
static void add(char *buf, size_t *len, const char *fmt, ...) __attribute__((format(printf, 3, 4)));

static void add(char *buf, size_t *len, const char *fmt, ...)
{
    if (*len >= JSON_MAX) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf + *len, JSON_MAX - *len, fmt, ap);
    va_end(ap);
    if (n > 0) {
        *len += (size_t)n;
    }
}

static void add_sensor(char *buf, size_t *len, const app_sensor_t *s, int64_t now)
{
    add(buf, len, "{\"id\":");
    if (s->id) {
        add(buf, len, "\"%016" PRIx64 "\"", s->id);
    } else {
        add(buf, len, "null");
    }
    add(buf, len, ",\"assigned\":%s,\"present\":%s", s->assigned ? "true" : "false", s->present ? "true" : "false");
    if (s->last_ok_ms >= 0) {
        add(buf, len, ",\"tempC\":%.2f,\"ageS\":%" PRId64, (double)(s->value_k - 273.15f), (now - s->last_ok_ms) / 1000);
    } else {
        add(buf, len, ",\"tempC\":null,\"ageS\":null");
    }
    add(buf, len, "}");
}

static esp_err_t status_get(httpd_req_t *req)
{
    app_status_t st;
    app_sensors_t sens;
    app_status_get(&st);
    app_sensors_get(&sens);
    int64_t now = app_now_ms();

    char *buf = malloc(JSON_MAX);
    if (!buf) {
        return espos_httpd_send_error(req, "503 Service Unavailable", "no_memory", "out of memory");
    }
    size_t len = 0;
    add(buf, &len, "{\"uptimeS\":%" PRId64, now / 1000);
    add(buf, &len, ",\"heap\":{\"internalFree\":%u,\"internalMin\":%u}",
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
        (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));

    /* K1 energised blocks the compressor; K2 energised runs the fan. */
    add(buf, &len, ",\"relays\":{\"k1\":%s,\"k2\":%s}", st.k1_on ? "true" : "false", st.fan_on ? "true" : "false");
    add(buf, &len, ",\"bench\":{\"on\":%s,\"leftS\":%" PRId32 "}", st.bench ? "true" : "false", st.bench_left_s);
    add(buf, &len, ",\"control\":{\"stage\":\"%s\",\"reason\":\"%s\",\"demand\":%s,\"resting\":%s,\"setpointC\":%.1f}",
        fridge_stage_name(st.stage), fridge_reason_text(st.reason), st.demand ? "true" : "false",
        st.resting ? "true" : "false", (double)(st.setpoint_k - 273.15f));

    add(buf, &len, ",\"sensors\":{");
    for (int r = 0; r < APP_SENSOR_COUNT; r++) {
        add(buf, &len, "%s\"%s\":", r ? "," : "", ROLE_KEY[r]);
        add_sensor(buf, &len, &sens.s[r], now);
    }
    add(buf, &len, "},\"bus\":[");
    for (int i = 0; i < sens.n_bus && i < APP_BUS_MAX; i++) {
        add(buf, &len, "%s\"%016" PRIx64 "\"", i ? "," : "", sens.bus[i]);
    }
    add(buf, &len, "],\"alarms\":{");
    for (int id = 0; id < FRIDGE_ALARM_COUNT; id++) {
        add(buf, &len, "%s\"%s\":\"%s\"", id ? "," : "", fridge_alarm_key((fridge_alarm_id_t)id),
            fridge_level_name(st.alarm_level[id]));
    }
    add(buf, &len, "}}");

    esp_err_t err = len < JSON_MAX ? espos_httpd_send_json(req, NULL, buf)
                                   : espos_httpd_send_error(req, "500 Internal Server Error", "too_long", "status too long");
    free(buf);
    return err;
}

esp_err_t api_start(void)
{
    static const httpd_uri_t uri = {.uri = "/api/v1/app/status", .method = HTTP_GET, .handler = status_get};
    return espos_httpd_register(&uri);
}
