# SPDX-FileCopyrightText: 2026 Thomas Christoffel
# SPDX-License-Identifier: Apache-2.0
#
# espos_ota and espos_sk are listed although not every file calls them:
# espOS consumers build with IDF's MINIMAL_BUILD, so a component nothing
# requires is not compiled, and espos_start() starts only what is in the
# build. Without espos_ota the device could never be updated in the field.
idf_component_register(
    SRCS app_main.c app_state.c sensors.c control.c ui.c api.c
    INCLUDE_DIRS "."
    PRIV_REQUIRES atoms3r_hal fridge_logic esp_driver_gpio
                  espos_core espos_config espos_httpd espos_sk espos_ota espos_sensors espos_tone
                  esp_timer lvgl__lvgl)

# The "fridge" and "sound" settings namespaces. After idf_component_register.
espos_config_add_descriptor(config/fridge.json)
espos_config_add_descriptor(config/sound.json)
espos_config_add_descriptor(config/bench.json)
