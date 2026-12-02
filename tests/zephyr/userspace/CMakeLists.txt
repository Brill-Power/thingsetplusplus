cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})

project(thingset_plus_plus_zephyr_userspace_test)

set(CMAKE_CXX_STANDARD 20)

target_sources(app PRIVATE src/main.cpp src/can.cpp src/both.cpp ../ip/src/test_network.c)
target_include_directories(app PRIVATE ../ip/src)

# The tests are held to the same warning set as the library
target_link_libraries(app PRIVATE thingset_strict_interface)

# User threads may only touch memory that is in a partition of their memory domain.
# Put every global of ThingSet++ (the node registry, ...) and of this test (the
# properties) into the partition that the test adds to its domain.
foreach(library thingset++ app)
    set_property(TARGET zephyr_property_target APPEND PROPERTY COMPILE_OPTIONS
                 "-l" $<TARGET_FILE_NAME:${library}> "thingset_partition")
endforeach()
