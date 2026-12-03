target_sources(thingset++ PRIVATE can_listener.c
    can_receiver.c
    can_sender.c
    CanFrame.cpp
    ThingSetZephyrCanInterface.cpp
    ThingSetZephyrCanClientTransport.cpp
    ThingSetZephyrCanServerTransport.cpp
    ThingSetZephyrCanSubscriptionTransport.cpp
    ThingSetZephyrCanRequestResponseContext.cpp)

# see src/CMakeLists.txt
target_sources(thingset++_kernel PRIVATE can_kernel_objects.c can_access.c)

add_subdirectory(isotp)