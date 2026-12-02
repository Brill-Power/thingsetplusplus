/*
 * Copyright (c) 2026 Brill Power.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The CAN transport used by a thread in user mode: the access that
 * thingset_can_grant_access() gives, and the threads that the transport starts.
 *
 * The frames go no further than the controller, which is in loopback mode.
 */
#include "partition.hpp"
#include <canbus/can_listener.h>
#include <canbus/can_receiver.h>
#include <canbus/can_sender.h>
extern "C" {
#include <canbus/isotp_fast.h>
}
#include <thingset++/can/zephyr/ThingSetZephyrCanInterface.hpp>
#include <thingset++/can/zephyr/thingset_can_access.h>
#include <zephyr/drivers/can.h>
#include <zephyr/ztest.h>

using namespace ThingSet::Can::Zephyr;

static const struct device *canDevice = DEVICE_DT_GET(DT_CHOSEN(zephyr_canbus));

#define TEST_FRAME_ID 0x1234567

/* Given by whichever thread of the transport a test is waiting for. A kernel object of
 * the test's own: K_SEM_DEFINE places it outside the partition, and the test threads are
 * granted access to it. */
K_SEM_DEFINE(transportThreadRan, 0, 1);

/* What that thread found; in the partition, like every other global of this file */
static volatile bool ranInUserMode;
static volatile uint32_t receivedId;
static volatile int sendResult;

static can_frame testFrame()
{
    can_frame frame = {};
    frame.id = TEST_FRAME_ID;
    frame.flags = CAN_FRAME_IDE;
    frame.dlc = 2;
    frame.data[0] = 0xCA;
    frame.data[1] = 0xFE;
    return frame;
}

static can_filter testFilter()
{
    can_filter filter = {};
    filter.id = TEST_FRAME_ID;
    filter.mask = CAN_EXT_ID_MASK;
    filter.flags = CAN_FILTER_IDE
#ifdef CAN_FILTER_DATA
                   | CAN_FILTER_DATA
#endif
        ;
    return filter;
}

static void onSent(int error, void *)
{
    sendResult = error;
    ranInUserMode = k_is_user_context();
    k_sem_give(&transportThreadRan);
}

static void onReceived(const can_frame *frame, void *)
{
    receivedId = frame->id;
    ranInUserMode = k_is_user_context();
    k_sem_give(&transportThreadRan);
}

static void listen(int id, void *)
{
    while (true) {
        can_frame frame;
        if (can_listener_receive(id, &frame, K_FOREVER) == 0) {
            receivedId = frame.id;
            ranInUserMode = k_is_user_context();
            k_sem_give(&transportThreadRan);
        }
    }
}

/* A context keeps the address of its options, and the ISO-TP thread reads them: they
 * have to be where that thread can, which the stack of the test's thread is not. */
static const isotp_fast_opts isotpOptions = {
    .bs = 0,
    .stmin = 0,
    .flags = 0,
    .addressing_mode = ISOTP_FAST_ADDRESSING_MODE_FIXED,
    .rx_mask = 0,
};

static void onMessage(net_buf *, int, isotp_fast_addr address, void *)
{
    receivedId = address.ext_id;
    ranInUserMode = k_is_user_context();
    k_sem_give(&transportThreadRan);
}

static void onMessageError(int8_t, isotp_fast_addr, void *)
{}

static void onMessageSent(int, isotp_fast_addr, void *)
{}

/* Runs in supervisor mode */
static void *setup(void)
{
    addThingSetPartition();

    zassert_true(device_is_ready(canDevice));
    (void)can_stop(canDevice);
    zassert_ok(can_set_mode(canDevice, CAN_MODE_LOOPBACK | CAN_MODE_FD));
    zassert_ok(can_start(canDevice));
    return nullptr;
}

/* Runs before each test, in the thread of the test, which is still in supervisor mode:
 * what the start-up code of an application does for its ThingSet thread. */
static void grantAccess(void *)
{
    zassert_ok(thingset_can_grant_access(canDevice, k_current_get()));
    k_object_access_grant(&transportThreadRan, k_current_get());

    k_sem_reset(&transportThreadRan);
    ranInUserMode = false;
    receivedId = 0;
    sendResult = -1;
}

/*
 * A thread that the kernel has yet to set up cannot be given anything that lasts: the
 * kernel would overwrite it when it does set the thread up. The call is to say so.
 * This is what an application gets that makes the call too early, for instance from an
 * initialisation function for a thread defined with K_THREAD_DEFINE.
 */

/* a kernel object, hence not among the globals that go into the partition; never started */
static __noinit struct k_thread threadNotCreated;

ZTEST(ZephyrUserspaceCanPriority, test_refused_for_thread_that_does_not_exist)
{
    zassert_equal(-ESRCH, thingset_can_grant_access(canDevice, &threadNotCreated));
}

/*
 * A user thread cannot start a thread of a higher priority than its own: the kernel
 * ends it for trying. The transport is to refuse instead.
 *
 * This suite runs before the one below, the suites being run in the order of their
 * names, and it has to: a thread of the transport that is running is not started again,
 * so nothing would be refused.
 */
ZTEST_USER(ZephyrUserspaceCanPriority, test_refused_to_thread_of_lower_priority)
{
    zassert_true(k_is_user_context());

    /* below every thread of the transport; a user thread may lower its own priority */
    k_thread_priority_set(k_current_get(), K_LOWEST_APPLICATION_THREAD_PRIO);

    can_frame frame = testFrame();
    can_filter filter = testFilter();

    zassert_equal(-EPERM, can_sender_submit(canDevice, &frame, nullptr, nullptr));
    zassert_equal(-EPERM, can_sender_send(canDevice, &frame, K_MSEC(100)));
    zassert_equal(-EPERM, can_receiver_add_filter(canDevice, &filter, onReceived, nullptr));
    zassert_equal(-EPERM, can_listener_start(canDevice, &filter, listen, nullptr));

    static isotp_fast_ctx context;
    isotp_fast_addr address = {};
    address.ext_id = 0x18DA0102;
    zassert_equal(ISOTP_N_ERROR, isotp_fast_bind(&context, canDevice, address, &isotpOptions, onMessage, nullptr,
                                                 onMessageError, onMessageSent));

    /* what an application sees of it */
    ThingSetZephyrCanInterface interface(canDevice);
    zassert_false(interface.bind(0x01));

    /* and the kernel has not ended this thread */
    zassert_true(k_is_user_context());
}

ZTEST_SUITE(ZephyrUserspaceCanPriority, NULL, setup, grantAccess, NULL, NULL);

/*
 * The threads of the transport, started by a user thread that has been granted access:
 * they do their work, and they are user threads themselves.
 */
ZTEST_USER(ZephyrUserspaceCanThreads, test_sender_thread)
{
    zassert_true(k_is_user_context());

    can_frame frame = testFrame();
    zassert_ok(can_sender_submit(canDevice, &frame, onSent, nullptr));
    zassert_ok(k_sem_take(&transportThreadRan, K_SECONDS(1)), "frame not sent");
    zassert_ok(sendResult);
    zassert_true(ranInUserMode, "sender thread is not a user thread");

    /* the form that waits for the frame */
    zassert_ok(can_sender_send(canDevice, &frame, K_SECONDS(1)));
}

ZTEST_USER(ZephyrUserspaceCanThreads, test_receiver_thread)
{
    zassert_true(k_is_user_context());

    can_filter filter = testFilter();
    int id = can_receiver_add_filter(canDevice, &filter, onReceived, nullptr);
    zassert_true(id >= 0, "no filter: %d", id);

    can_frame frame = testFrame();
    zassert_ok(can_sender_send(canDevice, &frame, K_SECONDS(1)));
    zassert_ok(k_sem_take(&transportThreadRan, K_SECONDS(1)), "frame not received");
    zassert_equal(TEST_FRAME_ID, receivedId);
    zassert_true(ranInUserMode, "receiver thread is not a user thread");

    can_receiver_remove_filter(id);
}

/* A message from one node to another, both of them this one */
ZTEST_USER(ZephyrUserspaceCanThreads, test_isotp_thread)
{
    zassert_true(k_is_user_context());

    static isotp_fast_ctx node1;
    static isotp_fast_ctx node2;
    isotp_fast_addr toNode1 = {};
    toNode1.ext_id = 0x18DA0102;
    isotp_fast_addr toNode2 = {};
    toNode2.ext_id = 0x18DA0201;

    zassert_ok(
        isotp_fast_bind(&node1, canDevice, toNode1, &isotpOptions, onMessage, nullptr, onMessageError, onMessageSent));
    zassert_ok(
        isotp_fast_bind(&node2, canDevice, toNode2, &isotpOptions, onMessage, nullptr, onMessageError, onMessageSent));

    static const uint8_t message[] = { 0x01, 0x02, 0x03 };
    zassert_ok(isotp_fast_send(&node1, message, sizeof(message), toNode2, nullptr));
    zassert_ok(k_sem_take(&transportThreadRan, K_SECONDS(1)), "message not received");
    zassert_equal(toNode2.ext_id, receivedId);
    zassert_true(ranInUserMode, "ISO-TP thread is not a user thread");

    zassert_ok(isotp_fast_unbind(&node1));
    zassert_ok(isotp_fast_unbind(&node2));
}

/* A listener's thread ends when the listener is stopped, and is started again for the
 * next one: more rounds than there are listeners to be had at once. */
ZTEST_USER(ZephyrUserspaceCanThreads, test_listener_threads)
{
    zassert_true(k_is_user_context());

    can_filter filter = testFilter();
    can_frame frame = testFrame();

    for (int round = 0; round < CONFIG_THINGSET_PLUS_PLUS_CAN_MAX_SUBSCRIPTIONS + 2; round++) {
        k_sem_reset(&transportThreadRan);
        ranInUserMode = false;
        receivedId = 0;

        int id = can_listener_start(canDevice, &filter, listen, nullptr);
        zassert_true(id >= 0, "no listener in round %d: %d", round, id);

        zassert_ok(can_sender_send(canDevice, &frame, K_SECONDS(1)));
        zassert_ok(k_sem_take(&transportThreadRan, K_SECONDS(1)), "frame not received in round %d", round);
        zassert_equal(TEST_FRAME_ID, receivedId);
        zassert_true(ranInUserMode, "listener thread is not a user thread");

        can_listener_stop(id);
    }
}

ZTEST_SUITE(ZephyrUserspaceCanThreads, NULL, setup, grantAccess, NULL, NULL);
