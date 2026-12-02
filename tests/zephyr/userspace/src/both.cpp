/*
 * Copyright (c) 2026 Brill Power.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * A thread that uses the CAN transport and the IP transport, as a node does that
 * passes on over one what it hears over the other.
 *
 * It is given the use of each (thingset_can_grant_access(), thingset_ip_grant_access())
 * and one resource pool for both, from which the kernel serves every thread of the
 * transports that waits on several things at once. This suite runs after those that
 * start the threads of the CAN transport, and starts those of a server over IP: from
 * then on all of them are waiting at once, which is as much as is ever asked of the
 * pool.
 */
#include "partition.hpp"
#include "test_network.h"
#include <canbus/can_receiver.h>
#include <canbus/can_sender.h>
#include <thingset++/ThingSetClient.hpp>
#include <thingset++/ThingSetFunction.hpp>
#include <thingset++/ThingSetServer.hpp>
#include <thingset++/can/zephyr/thingset_can_access.h>
#include <thingset++/ip/sockets/ThingSetSocketClientTransport.hpp>
#include <thingset++/ip/sockets/ThingSetSocketServerTransport.hpp>
#include <thingset++/ip/sockets/thingset_ip_access.hpp>
#include <zephyr/drivers/can.h>
#include <zephyr/sys/sys_heap.h>
#include <zephyr/ztest.h>
#include <array>
#include <atomic>

using namespace ThingSet;
using namespace ThingSet::Ip::Sockets;

/* the resource pool of the transports, which is theirs and not for applications */
extern "C" struct k_heap thingset_resource_heap;

static const struct device *canDevice = DEVICE_DT_GET(DT_CHOSEN(zephyr_canbus));

#define CAN_FRAME_ID 0x1765432

/* Set by the receiver thread of the CAN transport. Not a semaphore: that thread was
 * started by a test of another suite, with the access which that test had, and can be
 * given no more by this one. */
static std::atomic<int> framesReceived;

ThingSetUserFunction<0x2100, 0x0, "xHandledInUserMode", int> handledInUserMode([]() { return k_is_user_context() ? 1 : 0; });

/* Made by the setup of the suite, in supervisor mode */
static ThingSetSocketServerTransport &ipTransport()
{
    static ThingSetSocketServerTransport transport(test_network_interface());
    return transport;
}

using Server = decltype(ThingSetServerBuilder::build(ipTransport()));

static Server &ipServer()
{
    static Server instance = ThingSetServerBuilder::build(ipTransport());
    return instance;
}

static void *setup(void)
{
    addThingSetPartition();
    (void)ipServer();

    zassert_true(device_is_ready(canDevice));
    (void)can_stop(canDevice);
    zassert_ok(can_set_mode(canDevice, CAN_MODE_LOOPBACK | CAN_MODE_FD));
    zassert_ok(can_start(canDevice));
    return nullptr;
}

/* Before each test, in the thread of the test, which is still in supervisor mode: a
 * call for each transport */
static void grantAccess(void *)
{
    zassert_ok(thingset_can_grant_access(canDevice, k_current_get()));
    zassert_ok(thingset_ip_grant_access(ipTransport(), k_current_get()));
}

ZTEST_USER(ZephyrUserspaceTransports, test_can_and_ip_at_once)
{
    zassert_true(k_is_user_context());

    /* the server over IP: this starts its threads, the last of the transports' */
    static bool listening;
    if (!listening) {
        listening = ipServer().listen();
        k_sleep(K_MSEC(100));
    }
    zassert_true(listening);

    /* the receiver thread of the CAN transport, should no test before have started it */
    can_filter filter = {};
    filter.id = CAN_FRAME_ID;
    filter.mask = CAN_EXT_ID_MASK;
    filter.flags = CAN_FILTER_IDE
#ifdef CAN_FILTER_DATA
                   | CAN_FILTER_DATA
#endif
        ;
    int filterId = can_receiver_add_filter(
        canDevice, &filter, [](const can_frame *, void *) { framesReceived++; }, nullptr);
    zassert_true(filterId >= 0, "no filter: %d", filterId);

    static std::array<uint8_t, 64> rxBuffer;
    static std::array<uint8_t, 64> txBuffer;
    int canResult = 0;
    bool ipResult = true;
    int inUserMode = 0;
    for (int round = 0; round < 5 && canResult == 0 && ipResult; round++) {
        /* a frame over CAN, sent and received by threads of the transport */
        can_frame frame = {};
        frame.id = CAN_FRAME_ID;
        frame.flags = CAN_FRAME_IDE;
        frame.dlc = 1;
        frame.data[0] = (uint8_t)round;
        int before = framesReceived;
        canResult = can_sender_send(canDevice, &frame, K_SECONDS(1));
        for (int i = 0; i < 100 && canResult == 0 && framesReceived == before; i++) {
            k_sleep(K_MSEC(10));
        }
        if (canResult == 0 && framesReceived == before) {
            canResult = -ETIMEDOUT;
        }

        /* a request over IP, handled by a thread of the server */
        ThingSetSocketClientTransport transport(TEST_NETWORK_ADDRESS);
        ThingSetClient client(transport, rxBuffer, txBuffer);
        ipResult = client.connect() && client.exec(0x2100, &inUserMode).success();
    }
    can_receiver_remove_filter(filterId);

    zassert_ok(canResult, "the frame over CAN did not get through");
    zassert_true(ipResult, "the request over IP did not get through");
    zassert_equal(1, inUserMode, "the server over IP did not handle the request in user mode");
}

/* The pool has had room for all that was asked of it, with the threads of both
 * transports waiting at once */
ZTEST(ZephyrUserspaceTransports, test_resource_pool_has_room)
{
    struct sys_memory_stats stats;
    zassert_ok(sys_heap_runtime_stats_get(&thingset_resource_heap.heap, &stats));
    size_t total = stats.free_bytes + stats.allocated_bytes;

    printk("resource pool: %u of %u bytes in use, %u at most\n", (unsigned int)stats.allocated_bytes,
           (unsigned int)total, (unsigned int)stats.max_allocated_bytes);
    /* four threads wait: the receiver and ISO-TP threads of the CAN transport, and the
     * accept and handler threads of the server over IP */
    zassert_true(stats.allocated_bytes > 0, "no thread of the transports is waiting");
    zassert_true(stats.max_allocated_bytes < total, "the pool has been used up");
}

ZTEST_SUITE(ZephyrUserspaceTransports, NULL, setup, grantAccess, NULL, NULL);
