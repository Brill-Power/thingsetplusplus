/*
 * Copyright (c) 2026 Brill Power.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * A thread that uses the CAN and IP transports, as a gateway does. This suite runs after
 * those that start the CAN threads and starts a server over IP: from then on every
 * thread of the transports waits at once, which is the most ever asked of the resource
 * pool.
 */
#include "partition.hpp"
#include "test_network.h"
#include <array>
#include <atomic>
#include <canbus/can_receiver.h>
#include <canbus/can_sender.h>
#include <new>
#include <string>
#include <thingset++/ThingSetClient.hpp>
#include <thingset++/ThingSetFunction.hpp>
#include <thingset++/ThingSetPersistence.hpp>
#include <thingset++/ThingSetServer.hpp>
#include <thingset++/can/zephyr/ThingSetZephyrCanClientTransport.hpp>
#include <thingset++/can/zephyr/ThingSetZephyrCanInterface.hpp>
#include <thingset++/can/zephyr/ThingSetZephyrCanServerTransport.hpp>
#include <thingset++/can/zephyr/thingset_can_access.h>
#include <thingset++/ip/sockets/ThingSetSocketClientTransport.hpp>
#include <thingset++/ip/sockets/ThingSetSocketServerTransport.hpp>
#include <thingset++/ip/sockets/thingset_ip_access.hpp>
#include <zephyr/drivers/can.h>
#include <zephyr/sys/sys_heap.h>
#include <zephyr/ztest.h>

using namespace ThingSet;
using namespace ThingSet::Can::Zephyr;
using namespace ThingSet::Ip::Sockets;

/* the resource pool of the transports, which is theirs and not for applications */
extern "C" struct k_heap thingset_resource_heap;

static const struct device *canDevice = DEVICE_DT_GET(DT_CHOSEN(zephyr_canbus));

#define CAN_FRAME_ID 0x1765432

/* Set by the receiver thread of the CAN transport. Not a semaphore: that thread was
 * started by a test of another suite, with the access which that test had, and can be
 * given no more by this one. */
static std::atomic<int> framesReceived;

ThingSetUserFunction<0x2100, 0x0, "xHandledInUserMode", int> handledInUserMode([]() {
    return k_is_user_context() ? 1 : 0;
});

/*
 * A gateway: the server over IP passes a request for another node on to that node over
 * CAN, and the response back. The other node is a server over CAN on the same
 * controller, which is in loopback mode.
 *
 * The request is passed on by the handler thread of the server over IP, which has the
 * use of the CAN transport because the thread that told the server to listen had it.
 * The response comes back through the ISO-TP thread.
 */
#define CHILD_ADDRESS   0x31
#define GATEWAY_ADDRESS 0x32
#define CHILD_NODE_ID   "c0ffee0012345678"

static std::array<uint8_t, 512> childRxBuffer;
static std::array<uint8_t, 512> childTxBuffer;
static std::array<uint8_t, 512> forwardRxBuffer;
static std::array<uint8_t, 512> forwardTxBuffer;
static ThingSetZephyrCanInterface childInterface(canDevice);
static ThingSetZephyrCanInterface gatewayInterface(canDevice);
static ThingSetZephyrCanServerTransport childTransport(childInterface, childRxBuffer, childTxBuffer);
static auto childServer = ThingSetServerBuilder::build(childTransport);

/* Which thread passed the last request on, which thread handled it, and in what mode */
static std::atomic<k_tid_t> forwardingThread;
static std::atomic<k_tid_t> handlingThread;
static std::atomic<int> forwardedInUserMode;
static std::atomic<int> requestsForwarded;

ThingSetUserFunction<0x2200, 0x0, "xHandledByChild", int> handledByChild([]() {
    handlingThread = k_current_get();
    return k_is_user_context() ? 1 : 0;
});

/* A value that takes several CAN frames to send */
using ForwardedArray = std::array<float, 40>;
ThingSetReadWriteProperty<ForwardedArray> forwardedArray{ 0x2300, 0, "forwardedArray" };

/*
 * A save to the EEPROM that is asked for through a request, as an application offers
 * it: done by whichever thread of ThingSet++ handles the request, on its stack.
 */
static const struct device *eepromDevice = DEVICE_DT_GET(DT_CHOSEN(thingset_eeprom));

ThingSetReadWriteProperty<uint32_t, Subset::persisted> savedValue{ 0x2500, 0, "savedValue", 1 };

static std::atomic<k_tid_t> savingThread;
/* how much of its stack the thread had never used when it had saved */
static std::atomic<size_t> stackLeftAfterSave;

ThingSetUserFunction<0x2400, 0x0, "xSave", int> save([]() {
    ThingSetPersistence persistence(eepromDevice);
    int saved = persistence.save() ? 1 : 0;
    size_t unused = 0;
    k_thread_stack_space_get(k_current_get(), &unused);
    stackLeftAfterSave = unused;
    savingThread = k_current_get();
    return saved;
});

class Gateway : public ThingSetForwarder
{
public:
    int handleForward(ThingSetRequestContext &context, uint8_t *request, size_t requestLength, uint8_t *response,
                      size_t responseSize) override
    {
        forwardingThread = k_current_get();
        forwardedInUserMode = k_is_user_context() ? 1 : 0;
        requestsForwarded++;

        std::string nodeId;
        size_t length = context.rewrite(&request, requestLength, nodeId);
        if (length == 0 || nodeId != CHILD_NODE_ID) {
            context.setStatus(ThingSetStatusCode::notFound);
            return context.getHeaderLength();
        }

        /* A transport for this request, gone when the request is done, as a gateway has
         * it that learns of its nodes as it goes. It is not on the stack of this thread:
         * the ISO-TP thread writes the response into it, and a thread in user mode
         * cannot reach the stack of another. */
        alignas(ThingSetZephyrCanClientTransport) static uint8_t room[sizeof(ThingSetZephyrCanClientTransport)];
        auto *client = new (room)
            ThingSetZephyrCanClientTransport(gatewayInterface, CHILD_ADDRESS, forwardRxBuffer, forwardTxBuffer);
        int responseLength = -ENOTCONN;
        if (client->connect() && client->write(request, length)) {
            responseLength = client->read(response, responseSize);
        }
        client->~ThingSetZephyrCanClientTransport();

        if (responseLength > 0) {
            return responseLength;
        }
        context.setStatus(ThingSetStatusCode::gatewayTimeout);
        return context.getHeaderLength();
    }
};

static Gateway gateway;

/* Made by the setup of the suite, in supervisor mode */
static ThingSetSocketServerTransport &ipTransport()
{
    static ThingSetSocketServerTransport transport(test_network_interface());
    return transport;
}

using Server = decltype(ThingSetServerBuilder::build(ipTransport(), &gateway));

static Server &ipServer()
{
    static Server instance = ThingSetServerBuilder::build(ipTransport(), &gateway);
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

/* Runs in the test's thread, before it leaves supervisor mode */
static void grantAccess(void *)
{
    zassert_ok(thingset_can_grant_access(canDevice, k_current_get()));
    zassert_ok(thingset_ip_grant_access(ipTransport(), k_current_get()));
    grantHandlerAccess(k_current_get());
}

/* Tells the server over IP to listen, which starts its threads: once, by the first test
 * that needs it, in user mode and with the use of both transports */
static bool listenOverIp()
{
    static bool listening;
    if (!listening) {
        listening = ipServer().listen();
        k_sleep(K_MSEC(100));
    }
    return listening;
}

ZTEST_USER(ZephyrUserspaceTransports, test_can_and_ip_at_once)
{
    zassert_true(k_is_user_context());

    /* the server over IP: this starts its threads, the last of the transports' */
    zassert_true(listenOverIp());

    /* the receiver thread of the CAN transport, should no test before have started it */
    can_filter filter = {};
    filter.id = CAN_FRAME_ID;
    filter.mask = CAN_EXT_ID_MASK;
    filter.flags = CAN_FILTER_IDE
#ifdef CAN_FILTER_DATA
                   | CAN_FILTER_DATA
#endif
        ;
    int filterId =
        can_receiver_add_filter(canDevice, &filter, [](const can_frame *, void *) { framesReceived++; }, nullptr);
    zassert_true(filterId >= 0, "no filter: %d", filterId);

    static std::array<uint8_t, 64> rxBuffer;
    static std::array<uint8_t, 64> txBuffer;
    int canResult = 0;
    bool ipResult = true;
    int inUserMode = 0;
    for (int round = 0; round < 5 && canResult == 0 && ipResult; round++) {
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

        ThingSetSocketClientTransport transport(TEST_NETWORK_ADDRESS);
        ThingSetClient client(transport, rxBuffer, txBuffer);
        ipResult = client.connect() && client.exec(0x2100, &inUserMode).success();
    }
    can_receiver_remove_filter(filterId);

    zassert_ok(canResult, "the frame over CAN did not get through");
    zassert_true(ipResult, "the request over IP did not get through");
    zassert_equal(1, inUserMode, "the server over IP did not handle the request in user mode");
}

/* The other node, and the gateway's own place on the bus: set up once, by the first test
 * that needs them */
static bool nodesAreOnTheBus()
{
    static bool bound;
    if (!bound) {
        bound = childInterface.bind(CHILD_ADDRESS) && gatewayInterface.bind(GATEWAY_ADDRESS) && childServer.listen();
    }
    return bound;
}

/* Sends a request for the other node to the gateway, over TCP, and waits for the
 * response. Returns its length. */
static int forward(const uint8_t *request, size_t length, uint8_t *response, size_t size)
{
    static uint8_t message[64];
    const size_t idLength = strlen(CHILD_NODE_ID);
    __ASSERT_NO_MSG(idLength < 24 && 2 + idLength + length <= sizeof(message));
    message[0] = (uint8_t)ThingSetBinaryRequestType::forward;
    message[1] = 0x60 | (uint8_t)idLength; /* a text string, the identifier of the node */
    memcpy(&message[2], CHILD_NODE_ID, idLength);
    memcpy(&message[2 + idLength], request, length);

    ThingSetSocketClientTransport transport(TEST_NETWORK_ADDRESS);
    if (!transport.connect() || !transport.write(message, 2 + idLength + length)) {
        return -ENOTCONN;
    }
    return transport.read(response, size);
}

/* A request that arrives over IP for another node goes to that node over CAN, and the
 * response comes back: passed on by the handler thread of the server over IP, handled
 * by the ISO-TP thread, all of it in user mode */
ZTEST_USER(ZephyrUserspaceTransports, test_forward_from_ip_to_can)
{
    zassert_true(listenOverIp());

    zassert_true(nodesAreOnTheBus(), "the nodes could not be set up on the bus");

    static uint8_t response[512];
    const k_tid_t self = k_current_get();

    /* a call of a function, which fits in a frame each way */
    const uint8_t call[] = { (uint8_t)ThingSetBinaryRequestType::exec, 0x19, 0x22, 0x00, 0x80 };
    for (int round = 0; round < 5; round++) {
        int before = requestsForwarded;
        forwardingThread = nullptr;
        handlingThread = nullptr;
        int length = forward(call, sizeof(call), response, sizeof(response));
        zassert_true(length >= 2, "round %d: %d", round, length);
        zassert_equal(ThingSetStatusCode::changed, response[0], "round %d: status 0x%x", round, response[0]);
        zassert_equal(1, response[length - 1], "round %d: not handled in user mode", round);
        zassert_equal(before + 1, requestsForwarded.load(), "round %d", round);
        zassert_equal(1, forwardedInUserMode.load(), "round %d: not passed on in user mode", round);

        k_tid_t forwarder = forwardingThread;
        k_tid_t handler = handlingThread;
        zassert_not_null(forwarder);
        zassert_not_null(handler);
        zassert_true(forwarder != self, "passed on by the thread of the test");
        zassert_true(handler != self, "handled by the thread of the test");
        zassert_true(handler != forwarder, "handled by the thread that was to pass it on: it never went over CAN");
    }

    /* a value that takes several frames to come back */
    ForwardedArray values;
    for (size_t i = 0; i < values.size(); i++) {
        values[i] = 1.5f * i + 0.25f;
    }
    forwardedArray = values;
    const uint8_t get[] = { (uint8_t)ThingSetBinaryRequestType::get, 0x19, 0x23, 0x00 };
    int length = forward(get, sizeof(get), response, sizeof(response));
    zassert_true(length > (int)(values.size() * 5), "%d", length);
    zassert_equal(ThingSetStatusCode::content, response[0], "status 0x%x", response[0]);
    /* the last element, a single-precision float in network byte order */
    uint32_t last;
    memcpy(&last, &values.back(), sizeof(last));
    const uint8_t expected[] = { 0xfa, (uint8_t)(last >> 24), (uint8_t)(last >> 16), (uint8_t)(last >> 8),
                                 (uint8_t)last };
    zassert_mem_equal(expected, &response[length - sizeof(expected)], sizeof(expected));

    /* a request for a node that the gateway does not know */
    const uint8_t unknown[] = { (uint8_t)ThingSetBinaryRequestType::forward, 0x64, 'n',  'o', 'n', 'e',
                                (uint8_t)ThingSetBinaryRequestType::get,     0x19, 0x23, 0x00 };
    ThingSetSocketClientTransport transport(TEST_NETWORK_ADDRESS);
    zassert_true(transport.connect() && transport.write(const_cast<uint8_t *>(unknown), sizeof(unknown)));
    zassert_equal(1, transport.read(response, sizeof(response)));
    zassert_equal(ThingSetStatusCode::notFound, response[0], "status 0x%x", response[0]);
}

/* A save that is asked for through a request is done by the thread that handles the
 * request: the handler thread of the server over IP, or the ISO-TP thread for a request
 * that comes over CAN. Both have the EEPROM because the thread that started them had
 * it, and both have the stack for it. */
ZTEST_USER(ZephyrUserspaceTransports, test_save_asked_for_through_a_request)
{
    zassert_true(listenOverIp());
    zassert_true(nodesAreOnTheBus(), "the nodes could not be set up on the bus");
    const k_tid_t self = k_current_get();

    /* over IP, to the node itself */
    savedValue = 4;
    savingThread = nullptr;
    static std::array<uint8_t, 64> rxBuffer;
    static std::array<uint8_t, 64> txBuffer;
    int saved = 0;
    {
        ThingSetSocketClientTransport transport(TEST_NETWORK_ADDRESS);
        ThingSetClient client(transport, rxBuffer, txBuffer);
        zassert_true(client.connect());
        zassert_true(client.exec(0x2400, &saved).success());
    }
    zassert_equal(1, saved, "the save over IP failed");
    const k_tid_t ipThread = savingThread;
    const size_t ipStackLeft = stackLeftAfterSave;
    zassert_not_null(ipThread);
    zassert_true(ipThread != self);

    /* over CAN, to the other node, by way of the gateway */
    savedValue = 5;
    savingThread = nullptr;
    static uint8_t response[32];
    const uint8_t call[] = { (uint8_t)ThingSetBinaryRequestType::exec, 0x19, 0x24, 0x00, 0x80 };
    int length = forward(call, sizeof(call), response, sizeof(response));
    zassert_true(length >= 2, "%d", length);
    zassert_equal(ThingSetStatusCode::changed, response[0], "status 0x%x", response[0]);
    zassert_equal(1, response[length - 1], "the save over CAN failed");
    const k_tid_t canThread = savingThread;
    const size_t canStackLeft = stackLeftAfterSave;
    zassert_not_null(canThread);
    zassert_true(canThread != self);
    zassert_true(canThread != ipThread, "saved by the thread that was to pass the request on");

    printk("stack never used after a save: %u of %u bytes in the socket handler thread, %u of %u in the ISO-TP "
           "thread\n",
           (unsigned int)ipStackLeft, (unsigned int)CONFIG_THINGSET_PLUS_PLUS_SOCKET_HANDLER_THREAD_STACK_SIZE,
           (unsigned int)canStackLeft, (unsigned int)CONFIG_ISOTP_FAST_THREAD_STACK_SIZE);
    zassert_true(ipStackLeft > 0, "the socket handler thread used all of its stack");
    zassert_true(canStackLeft > 0, "the ISO-TP thread used all of its stack");

    /* what was saved last is what a load brings back */
    savedValue = 6;
    ThingSetPersistence persistence(eepromDevice);
    zassert_true(persistence.load());
    zassert_equal(5, savedValue.getValue());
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
    /* four threads wait: CAN receiver, ISO-TP, IP accept and IP handler */
    zassert_true(stats.allocated_bytes > 0, "no thread of the transports is waiting");
    zassert_true(stats.max_allocated_bytes < total, "the pool has been used up");
}

ZTEST_SUITE(ZephyrUserspaceTransports, NULL, setup, grantAccess, NULL, NULL);
