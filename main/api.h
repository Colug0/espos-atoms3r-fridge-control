/* SPDX-FileCopyrightText: 2026 Thomas Christoffel */
/* SPDX-License-Identifier: Apache-2.0 */
/* The firmware's own REST endpoint for the hardware page. */
#pragma once

#include "esp_err.h"

/* Registers GET /api/v1/app/status. After espos_start(). */
esp_err_t api_start(void);
