/* SPDX-FileCopyrightText: 2026 Thomas Christoffel */
/* SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include "esp_err.h"

/* Brings up the panel and LVGL and starts the UI task (display, button,
 * piezo). The button and piezo must be initialised. */
esp_err_t ui_start(void);
