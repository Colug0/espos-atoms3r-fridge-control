/* SPDX-FileCopyrightText: 2026 Thomas Christoffel */
/* SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include "esp_err.h"

/* Starts the control task. The relays must be initialised (released). */
esp_err_t control_start(void);
