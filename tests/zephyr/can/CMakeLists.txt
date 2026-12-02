cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})

project(thingset_plus_plus_zephyr_test)

set(CMAKE_CXX_STANDARD 20)

FILE(GLOB test_sources src/*.cpp)
target_sources(app PRIVATE ${test_sources})

# The tests are held to the same warning set as the library
target_link_libraries(app PRIVATE thingset_strict_interface)

# With CONFIG_USERSPACE (see userspace.conf) the tests run in user threads, which may
# only touch memory that is in a partition of their memory domain. Put every global of
# ThingSet++ and of the tests into the partition that the tests add to theirs.
if(CONFIG_USERSPACE)
    foreach(library thingset++ app)
        set_property(TARGET zephyr_property_target APPEND PROPERTY COMPILE_OPTIONS
                     "-l" $<TARGET_FILE_NAME:${library}> "thingset_partition")
    endforeach()
endif()
