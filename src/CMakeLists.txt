if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
  if(CMAKE_CXX_COMPILER_VERSION VERSION_LESS "12.0")
    message(FATAL_ERROR "Insufficient gcc version (need 12.0 or later)")
  endif()
endif()

target_sources(thingset++ PRIVATE Eui.cpp
    ThingSetBinaryDecoder.cpp
    ThingSetBinaryEncoder.cpp
    ThingSetEncoder.cpp
    ThingSetDecoder.cpp
    ThingSetNode.cpp
    ThingSetParentNode.cpp
    ThingSetRegistry.cpp)

if(ENABLE_TEXT_MODE)
    message("ThingSet++ text mode enabled")
    target_sources(thingset++ PRIVATE ThingSetTextDecoder.cpp
        ThingSetTextEncoder.cpp)
endif()

if(ENABLE_SERVER)
    message("ThingSet++ server enabled")
    target_sources(thingset++ PRIVATE ThingSetRequestContext.cpp
        ThingSetRequestFraming.cpp
        ThingSetServer.cpp)
endif()

if(ENABLE_CLIENT)
    message("ThingSet++ client enabled")
    target_sources(thingset++ PRIVATE ThingSetClient.cpp ThingSetResult.cpp)
endif()

if(ENABLE_ZEPHYR AND (ENABLE_CAN OR ENABLE_SOCKETS))
    # Kernel objects must not be in memory that user threads can access, hence a library
    # apart from thingset++. The grant functions, which run in supervisor mode, go with it.
    zephyr_library_named("thingset++_kernel")
    target_link_libraries(thingset++_kernel PRIVATE thingset_strict_interface)
    target_sources(thingset++_kernel PRIVATE zephyr/kernel_objects.c)
    target_sources(thingset++ PRIVATE zephyr/transport_thread.c)
endif()

if(ENABLE_ASIO OR ENABLE_SOCKETS)
    message("ThingSet++ IP socket backend enabled")
    add_subdirectory(ip)
endif()

if(ENABLE_CAN OR ENABLE_SOCKETCAN)
    message("ThingSet++ CAN backend enabled")
    add_subdirectory(can)
endif()

if(ENABLE_ZEPHYR)
    target_sources(thingset++ PRIVATE ThingSetPersistence.cpp
        ZephyrLogRegistration.cpp)
    add_subdirectory(zephyr)
endif()
