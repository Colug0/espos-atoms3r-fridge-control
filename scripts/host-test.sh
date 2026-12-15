#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Thomas Christoffel
# SPDX-License-Identifier: Apache-2.0
#
# Builds and runs the host tests of the control logic (test/host). Needs only
# CMake and a C compiler, no ESP-IDF. CI runs the same script.
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
cmake -S "$root/test/host" -B "$root/build-host" -DCMAKE_BUILD_TYPE=Debug > /dev/null
cmake --build "$root/build-host" --parallel
ctest --test-dir "$root/build-host" --output-on-failure
