target_sources(thingset++ PRIVATE can_listener.c
    can_receiver.c
    can_sender.c
    CanFrame.cpp
    ThingSetZephyrCanInterface.cpp
    ThingSetZephyrCanClientTransport.cpp
    ThingSetZephyrCanServerTransport.cpp
    ThingSetZephyrCanSubscriptionTransport.cpp
    ThingSetZephyrCanRequestResponseContext.cpp)

add_subdirectory(isotp)