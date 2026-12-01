# Nothing to build when the module is disabled; creating the library anyway makes
# Zephyr warn about a library with no sources.
if(NOT CONFIG_THINGSET_PLUS_PLUS)
    return()
endif()

zephyr_library_named("thingset++")

# Strict compiler diagnostics, on top of Zephyr's baseline (-Wall and a few more), for
# the library and for the Zephyr tests (which link thingset_strict_interface to 'app').
# Applications that use the library are not affected. Because a Zephyr library links
# zephyr_interface first, these land after Zephyr's flags, which is what lets a check
# that Zephyr turns off be turned back on.
add_library(thingset_strict_interface INTERFACE)
target_compile_options(thingset_strict_interface INTERFACE
    -Wextra
    # Parts of -Wextra that fire inside Zephyr headers (shell.h)
    -Wno-missing-field-initializers
    -Wno-cast-function-type
    # Part of -Wextra; not adopted (yet)
    -Wno-unused-parameter
    -Wshadow
    -Wduplicated-cond
    -Wlogical-op
    -Wnull-dereference
    -Wimplicit-fallthrough
    -Wformat=2
    -Walloca
    # Zephyr's baseline turns this one off
    -Wunused-but-set-variable
    "$<$<COMPILE_LANGUAGE:C>:-Wmissing-prototypes;-Wold-style-definition;-Wjump-misses-init;-Wpointer-sign>"
    "$<$<COMPILE_LANGUAGE:CXX>:-Woverloaded-virtual;-Wsuggest-override;-Wno-psabi>"
)
target_link_libraries(thingset++ PRIVATE thingset_strict_interface)

set(CMAKE_CXX_STANDARD 20)

get_filename_component(THINGSET_BASE ${CMAKE_CURRENT_SOURCE_DIR} DIRECTORY)

set(ENABLE_ZEPHYR ON)

if(DEFINED CONFIG_THINGSET_PLUS_PLUS_SERVER)
    set(ENABLE_SERVER ON)
endif()

if(DEFINED CONFIG_THINGSET_PLUS_PLUS_CLIENT)
    set(ENABLE_CLIENT ON)
endif()

if (DEFINED CONFIG_THINGSET_PLUS_PLUS_BACKEND_CAN)
    set(ENABLE_CAN ON)
endif()

if (DEFINED CONFIG_THINGSET_PLUS_PLUS_BACKEND_SOCKET)
    set(ENABLE_SOCKETS ON)
endif()

if (DEFINED CONFIG_THINGSET_PLUS_PLUS_PROTOCOL_TEXT)
    set(ENABLE_TEXT_MODE ON)
    add_definitions(-DENABLE_TEXT_MODE)
endif()

if (DEFINED CONFIG_THINGSET_PLUS_PLUS_ENHANCED_REPORTING)
    set(ENABLE_ENHANCED_REPORTING ON)
    add_definitions(-DENABLE_ENHANCED_REPORTING)
endif()

zephyr_include_directories(${THINGSET_BASE}/include)

add_subdirectory_ifdef(CONFIG_THINGSET_PLUS_PLUS ${THINGSET_BASE}/src build)
