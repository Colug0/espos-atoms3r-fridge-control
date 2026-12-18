# SPDX-FileCopyrightText: 2026 Thomas Christoffel
# SPDX-License-Identifier: Apache-2.0
#
# Host tests of the control logic: plain CMake and the host C compiler, no
# ESP-IDF. Run them with scripts/host-test.sh.
cmake_minimum_required(VERSION 3.22)
project(fridge_logic_host_tests C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
add_compile_options(-Wall -Wextra -Werror -Wshadow -Wconversion -Wno-sign-conversion)

set(LOGIC ${CMAKE_CURRENT_LIST_DIR}/../../components/fridge_logic)
add_library(fridge_logic STATIC ${LOGIC}/src/controller.c ${LOGIC}/src/alarms.c ${LOGIC}/src/fan.c)
target_include_directories(fridge_logic PUBLIC ${LOGIC}/include)

enable_testing()
foreach(t test_controller test_alarms test_fan)
    add_executable(${t} ${t}.c)
    target_link_libraries(${t} PRIVATE fridge_logic)
    add_test(NAME ${t} COMMAND ${t})
endforeach()
