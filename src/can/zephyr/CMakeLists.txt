target_sources(thingset++ PRIVATE can_listener.c
    can_receiver.c
    can_sender.c
    can_thread.c
    CanFrame.cpp
    ThingSetZephyrCanInterface.cpp
    ThingSetZephyrCanClientTransport.cpp
    ThingSetZephyrCanServerTransport.cpp
    ThingSetZephyrCanSubscriptionTransport.cpp
    ThingSetZephyrCanRequestResponseContext.cpp)

# The kernel objects are built into a library of their own: an application that runs
# ThingSet++ in user threads gives them access to the data of the thingset++ library,
# and kernel objects must not be in memory that user threads can access. With them is
# the function that grants a thread access to them.
zephyr_library_named("thingset++_kernel")
target_sources(thingset++_kernel PRIVATE can_kernel_objects.c can_access.c)
target_link_libraries(thingset++_kernel PRIVATE thingset_strict_interface)

add_subdirectory(isotp)