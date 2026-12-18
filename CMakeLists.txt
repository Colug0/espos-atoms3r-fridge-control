# SPDX-FileCopyrightText: 2026 Thomas Christoffel
# SPDX-License-Identifier: Apache-2.0
#
# espos-atoms3r-fridge-control: an ESP-IDF 6 project on espOS (espos/
# submodule). WiFi, config, the web UI, Signal K, mDNS, the health watchdog
# and signed OTA come from espOS; this project adds the AtomS3R HAL, the
# DS18B20 bus, the relays and the compressor controller.
#
# Build (WSL2, the path must not contain spaces):
#   . ~/esp/esp-idf-v6.1.1/export.sh
#   scripts/build.sh -B build build
cmake_minimum_required(VERSION 3.22)

# The AtomS3R carries 8 MB flash. espOS's 8mb.csv: two 3 MB app slots and
# the web UI. A device keeps the table it was first flashed with (OTA
# replaces app slots, never the table).
include("${CMAKE_CURRENT_LIST_DIR}/espos/cmake/espos_project.cmake")
espos_project_prologue(NAME "fridge-control"
                       PARTITIONS "${ESPOS_PARTITIONS_DIR}/8mb.csv")

# espOS's web UI plus the Hardware tab, built by `npm run build` in ui/ and
# committed as ui-dist/. Named before project() so espos_httpd builds it into
# the app image: an OTA update then brings the page along with the firmware.
idf_build_set_property(ESPOS_HTTPD_UI_DIR "${CMAKE_CURRENT_LIST_DIR}/ui-dist")

# The registry "app" and the OTA project check. Never rename it: every device
# in the field would refuse the renamed firmware's updates.
project(fridge_control)

espos_project_ui_partition(NAME "fridge-control")
