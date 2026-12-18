# SPDX-FileCopyrightText: 2026 Thomas Christoffel
# SPDX-License-Identifier: Apache-2.0
#
# Pure logic, no ESP-IDF headers: test/host builds the same sources with the
# host compiler.
idf_component_register(
    SRCS src/controller.c src/alarms.c src/fan.c
    INCLUDE_DIRS include)
