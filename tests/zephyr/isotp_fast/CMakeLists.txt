# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(isotp_fast_conformance_test)

target_sources(app PRIVATE src/main.c)

# The tests are held to the same warning set as the library
target_link_libraries(app PRIVATE thingset_strict_interface)
