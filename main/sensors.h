/* SPDX-FileCopyrightText: 2026 Thomas Christoffel */
/* SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include "esp_err.h"

/* Opens the 1-Wire bus and starts the task that fills app_sensors_t. */
esp_err_t sensors_start(void);
