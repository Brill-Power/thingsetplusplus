/*
 * Copyright (c) 2025 Brill Power.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include <zephyr/ztest.h>
#include <zephyr/sys/byteorder.h>
#ifdef CONFIG_USERSPACE
#include <zephyr/app_memory/app_memdomain.h>
#endif

#include <thingset++/can/zephyr/thingset_can_access.h>
#include <thingset++/can/zephyr/ThingSetZephyrCanClientTransport.hpp>
#include <thingset++/can/zephyr/ThingSetZephyrCanServerTransport.hpp>
#include <thingset++/can/zephyr/ThingSetZephyrCanSubscriptionTransport.hpp>
#include <thingset++/ThingSetClient.hpp>
#include <thingset++/ThingSetServer.hpp>
#include <thingset++/ThingSetFunction.hpp>
#include <array>
#include <atomic>
#include <cstdlib>
#include <new>

LOG_MODULE_REGISTER(thingsetplusplustest, CONFIG_THINGSET_PLUS_PLUS_LOG_LEVEL);

using namespace ThingSet::Can::Zephyr;
using namespace ThingSet;

static const struct device *canDevice = DEVICE_DT_GET(DT_CHOSEN(zephyr_canbus));

/*
 * The server is on the same controller as the client, which talks to itself; or, with
 * CONFIG_THINGSET_PLUS_PLUS_TEST_TWO_CONTROLLERS, on one of its own that is wired to
 * that of the client (see two_controllers.conf). The tests play other nodes from the
 * controller of the client, unless the client is to hear them.
 */
#ifdef CONFIG_THINGSET_PLUS_PLUS_TEST_TWO_CONTROLLERS
#define TWO_CONTROLLERS 1
static const struct device *serverCanDevice = DEVICE_DT_GET(DT_CHOSEN(thingset_test_canbus_server));
#else
#define TWO_CONTROLLERS 0
static const struct device *serverCanDevice = DEVICE_DT_GET(DT_CHOSEN(zephyr_canbus));
#endif

/*
 * With CONFIG_USERSPACE the tests, the threads they start and the threads of the
 * transport all run in user mode. That asks three things of this file, none of which
 * does any harm without it:
 *
 * - Its globals and those of ThingSet++ are in a partition that the threads can reach
 *   (see CMakeLists.txt). Its kernel objects must not be: the kernel ignores one that it
 *   finds there. They are defined with the macros that place them elsewhere, or with
 *   __noinit.
 * - A thread has to be given access to the kernel objects that it uses, in supervisor
 *   mode: grantAccess().
 * - A thread cannot reach the stack of another. What a thread of the transport is handed
 *   (a transport, a server, a buffer to send from) cannot be a local variable of the
 *   thread that hands it over: Shared and Local below.
 */
#ifdef CONFIG_USERSPACE
K_APPMEM_PARTITION_DEFINE(thingset_partition);
#endif

/// @brief Room for an object among the globals.
template <typename T> struct Shared
{
    alignas(T) unsigned char storage[sizeof(T)];
};

/// @brief An object with the lifetime of a local variable, but in room that is not on
/// the stack. The factory returns the object, which is constructed in place.
template <typename T> class Local
{
    T *_object;

public:
    template <typename Factory>
    Local(Shared<T> &room, Factory &&factory) : _object(new (room.storage) T(factory()))
    {}

    ~Local()
    {
        _object->~T();
    }

    Local(const Local &) = delete;
    Local &operator=(const Local &) = delete;

    T &operator*()
    {
        return *_object;
    }

    T *operator->()
    {
        return _object;
    }
};

std::array<uint8_t, 1024> serverRxBuffer;
std::array<uint8_t, 1024> serverTxBuffer;
std::array<uint8_t, 1024> clientRxBuffer;
std::array<uint8_t, 1024> clientTxBuffer;
ThingSetZephyrCanInterface serverInterface(serverCanDevice);
ThingSetZephyrCanInterface clientInterface(canDevice);
ThingSetZephyrCanServerTransport canServerTransport(serverInterface, serverRxBuffer, serverTxBuffer);
ThingSetZephyrCanClientTransport canClientTransport(clientInterface, 0x01, clientRxBuffer, clientTxBuffer);

ThingSetReadWriteProperty<float> totalVoltage { 0x300, 0, "totalVoltage", 24.0f };

ThingSetReadWriteProperty<uint32_t, Subset::persisted> identifier { 0x20, 0, "identifier", 1 };

ThingSetUserFunction<0x1000, 0x0, "xAddNumber", int, int, int> doSomething([](auto x, auto y) { return x + y; });

/* Reports the mode of the thread that handles the request */
ThingSetUserFunction<0x1100, 0x0, "xIsUserContext", int> isUserContext([]() { return k_is_user_context() ? 1 : 0; });

/* With CONFIG_USERSPACE, nothing that the tests or the transport run is in supervisor mode */
#define EXPECT_USER_MODE IS_ENABLED(CONFIG_USERSPACE)

/* Big enough that a message carrying it does not fit in a single ISO-TP frame, nor
 * in a single flow-control block (8 consecutive frames of at most 63 bytes): 150
 * floats encode to 750 bytes, i.e. a first frame and 12 consecutive frames. */
using LargeArray = std::array<float, 150>;
ThingSetReadWriteProperty<LargeArray> largeArray { 0x400, 0, "largeArray" };

/* Not as big: a report that carries it is of fewer frames than a subscription can keep
 * waiting (CONFIG_THINGSET_PLUS_PLUS_CAN_SUBSCRIPTION_QUEUE_DEPTH), where one that
 * carries the large array is of more. */
using MediumArray = std::array<float, 100>;
ThingSetReadWriteProperty<MediumArray> mediumArray { 0x401, 0, "mediumArray" };

#ifdef CONFIG_ARCH_POSIX
#define TEST_THREAD_STACK_SIZE CONFIG_ARCH_POSIX_RECOMMENDED_STACK_SIZE
#else
#define TEST_THREAD_STACK_SIZE 8192
#endif

static __noinit k_thread serverThread;
K_THREAD_STACK_DEFINE(serverStack, TEST_THREAD_STACK_SIZE);

static __noinit k_thread clientThread;
K_THREAD_STACK_DEFINE(clientStack, TEST_THREAD_STACK_SIZE);

/* Reports and control messages are received on the same bus that they are
 * sent on. The subscriptions are made once, in the setup of the ZephyrReports suite:
 * their listener threads run for as long as the transports exist. */
ThingSetZephyrCanSubscriptionTransport reportSubscription(clientInterface);
ThingSetZephyrCanControlSubscriptionTransport controlSubscription(clientInterface);

K_SEM_DEFINE(reportArrived, 0, 1);
K_SEM_DEFINE(controlArrived, 0, 1);
#if TWO_CONTROLLERS
/* for the tests of what arrives while the transport is held off */
K_SEM_DEFINE(burstRequested, 0, 1);
K_SEM_DEFINE(burstCompleted, 0, 1);
CAN_MSGQ_DEFINE(peerFrames, 8);
#endif

struct Received
{
    k_sem *arrived;
    uint8_t source;
    bool inUserMode;
    bool decoded;
    bool hasVoltage;
    float voltage;
    bool hasArray;
    LargeArray array;
    bool hasMediumArray;
    MediumArray mediumArray;
};

static Received report = { .arrived = &reportArrived };
static Received control = { .arrived = &controlArrived };

/* Decodes into the Received rather than, as ThingSetListener does, into the node
 * with the reported ID: on a single node that is the very property being published. */
static void receive(Received &received, const Can::CanID &sender, ThingSetBinaryDecoder &decoder)
{
    uint16_t subset;
    received.inUserMode = k_is_user_context();
    received.source = sender.getSource();
    received.hasVoltage = false;
    received.hasArray = false;
    received.hasMediumArray = false;
    received.decoded = decoder.decode(&subset) && decoder.decodeMap<uint16_t>([&](uint16_t &id) {
        if (id == 0x300) {
            received.hasVoltage = true;
            return decoder.decode(&received.voltage);
        }
        if (id == 0x400) {
            received.hasArray = true;
            return decoder.decode(&received.array);
        }
        if (id == 0x401) {
            received.hasMediumArray = true;
            return decoder.decode(&received.mediumArray);
        }
        return false;
    });
    k_sem_give(received.arrived);
}

K_SEM_DEFINE(serverStarted, 0, 1);
K_SEM_DEFINE(serverCompleted, 0, 1);
K_SEM_DEFINE(clientCompleted, 0, 1);

using Server = decltype(ThingSetServerBuilder::build(canServerTransport));

static void runServer(void *, void *, void *)
{
    LOG_INF("Server starting up");
    /* requests are handled by the ISO-TP thread */
    static Shared<Server> room;
    Local<Server> server(room, [] { return ThingSetServerBuilder::build(canServerTransport); });
    server->listen();
    k_sem_give(&serverStarted);
    k_sem_take(&clientCompleted, K_FOREVER);
    LOG_INF("Server shutting down");
    k_sem_give(&serverCompleted);
}

/* Without CONFIG_USERSPACE the options have no effect */
#define CREATE_AND_RUN(thread, stack, function) \
    k_thread_create(&thread, stack, K_THREAD_STACK_SIZEOF(stack), function, NULL, NULL, NULL, 2, \
                    K_USER | K_INHERIT_PERMS, K_NO_WAIT);

static k_tid_t createAndRunServer()
{
    return CREATE_AND_RUN(serverThread, serverStack, runServer);
}

static k_tid_t createAndRunClient(k_thread_entry_t runner)
{
    return CREATE_AND_RUN(clientThread, clientStack, runner);
}

// name needs to be this to make stupid twister check pass
// variadic so test bodies may contain top-level commas (e.g. template args)
#define ZCLIENT_SERVER_TEST(test_name, ...) \
ZTEST_USER(ZephyrClientServer, test_name) \
{ \
    k_sem_reset(&serverStarted); \
    k_sem_reset(&serverCompleted); \
    k_sem_reset(&clientCompleted); \
\
    createAndRunServer(); \
\
    k_sem_take(&serverStarted, K_FOREVER); \
\
    createAndRunClient([](auto, auto, auto) \
    { \
        LOG_INF("Creating client"); \
        /* a request of more than one frame is sent from here by the ISO-TP thread */ \
        static std::array<uint8_t, 1024> localRxBuffer; \
        static std::array<uint8_t, 1024> localTxBuffer; \
        ThingSetClient client(canClientTransport, localRxBuffer, localTxBuffer); \
        zassert_true(client.connect()); \
        LOG_INF("Client connected"); \
\
        __VA_ARGS__ \
\
        k_sem_give(&clientCompleted); \
    }); \
\
    k_sem_take(&serverCompleted, K_FOREVER); \
    /* the thread objects are reused by the next test: wait for both to have exited */ \
    k_thread_join(&clientThread, K_FOREVER); \
    k_thread_join(&serverThread, K_FOREVER); \
}

ZCLIENT_SERVER_TEST(test_get_float,
    float tv;
    auto result = client.get(0x300, tv);
    zassert_true(result.success());
    LOG_INF("result.code: 0x%x", result.code());
    zassert_equal(ThingSetStatusCode::content, result.code());
)

ZCLIENT_SERVER_TEST(test_exec_function,
    int value;
    auto result = client.exec(0x1000, &value, 2, 3);
    zassert_true(result.success());
    LOG_INF("result.code: 0x%x", result.code());
    zassert_equal(ThingSetStatusCode::changed, result.code());
    zassert_equal(5, value);
)

/* The client makes its requests, and the server handles them, in user mode if there is
 * one: the server's part is done by the ISO-TP thread. */
ZCLIENT_SERVER_TEST(test_mode_of_client_and_server,
    zassert_equal(EXPECT_USER_MODE, k_is_user_context(), "client thread");
    int handledInUserMode;
    auto result = client.exec(0x1100, &handledInUserMode);
    zassert_true(result.success());
    zassert_equal(EXPECT_USER_MODE, handledInUserMode, "thread that handled the request");
)

ZCLIENT_SERVER_TEST(test_update,
    auto result = client.update("totalVoltage", 25.0f);
    zassert_true(result.success());
    LOG_INF("result.code: 0x%x", result.code());
    zassert_equal(ThingSetStatusCode::changed, result.code());
    k_sleep(K_MSEC(100)); // `update` is async or something
    zassert_equal(25.0f, totalVoltage.getValue());
)

/* Multi-frame response to a single-frame request. Repeated, so that the ISO-TP
 * contexts of one transfer are released and reused by the next. */
ZCLIENT_SERVER_TEST(test_get_multi_frame_response,
    for (int round = 0; round < 5; round++) {
        for (size_t i = 0; i < largeArray.size(); i++) {
            largeArray[i] = 0.5f * i + round;
        }
        LargeArray values {};
        int64_t start = k_uptime_get();
        auto result = client.get(0x400, values);
        LOG_INF("round %d: result.code: 0x%x after %d ms", round, result.code(), (int)(k_uptime_get() - start));
        zassert_true(result.success());
        zassert_equal(ThingSetStatusCode::content, result.code());
        for (size_t i = 0; i < values.size(); i++) {
            zassert_equal(0.5f * i + round, values[i], "round %d: element %d differs", round, (int)i);
        }
    }
)

/* Multi-frame request with a single-frame response. */
ZCLIENT_SERVER_TEST(test_update_multi_frame_request,
    for (int round = 0; round < 5; round++) {
        LargeArray values;
        for (size_t i = 0; i < values.size(); i++) {
            values[i] = 0.25f * i - round;
        }
        int64_t start = k_uptime_get();
        auto result = client.update("largeArray", values);
        LOG_INF("round %d: result.code: 0x%x after %d ms", round, result.code(), (int)(k_uptime_get() - start));
        zassert_true(result.success());
        zassert_equal(ThingSetStatusCode::changed, result.code());
        k_sleep(K_MSEC(100)); // as for test_update
        for (size_t i = 0; i < values.size(); i++) {
            zassert_equal(values[i], largeArray[i], "round %d: element %d differs", round, (int)i);
        }
    }
)

/* A report that fits in one frame of the multi-frame report protocol */
ZTEST_USER(ZephyrReports, test_report_round_trip)
{
    auto server = ThingSetServerBuilder::build(canServerTransport);
    for (int round = 0; round < 5; round++) {
        totalVoltage = 30.5f + round;
        k_sem_reset(report.arrived);
        zassert_true(server.publish(totalVoltage));
        zassert_ok(k_sem_take(report.arrived, K_SECONDS(1)), "round %d: no report received", round);
        zassert_true(report.decoded);
        zassert_equal(EXPECT_USER_MODE, report.inUserMode, "thread of the subscription");
        zassert_equal(0x01, report.source, "report from 0x%x", report.source);
        zassert_true(report.hasVoltage);
        zassert_false(report.hasArray);
        zassert_equal(30.5f + round, report.voltage);
    }
    totalVoltage = 24.0f;
}

/* A report that is spread over many frames and reassembled by the subscriber */
ZTEST_USER(ZephyrReports, test_report_multi_frame_round_trip)
{
    auto server = ThingSetServerBuilder::build(canServerTransport);
    for (int round = 0; round < 5; round++) {
        for (size_t i = 0; i < largeArray.size(); i++) {
            largeArray[i] = 0.125f * i + round;
        }
        totalVoltage = 40.0f + round;
        k_sem_reset(report.arrived);
        int64_t start = k_uptime_get();
        zassert_true(server.publish(largeArray, totalVoltage));
        zassert_ok(k_sem_take(report.arrived, K_SECONDS(2)), "round %d: no report received", round);
        LOG_INF("round %d: report received after %d ms", round, (int)(k_uptime_get() - start));
        zassert_true(report.decoded);
        zassert_equal(0x01, report.source, "report from 0x%x", report.source);
        zassert_true(report.hasArray);
        zassert_true(report.hasVoltage);
        zassert_equal(40.0f + round, report.voltage);
        for (size_t i = 0; i < report.array.size(); i++) {
            zassert_equal(0.125f * i + round, report.array[i], "round %d: element %d differs", round, (int)i);
        }
    }
    totalVoltage = 24.0f;
}

/* A control message (single-frame report) */
ZTEST_USER(ZephyrReports, test_control_round_trip)
{
    for (int round = 0; round < 5; round++) {
        totalVoltage = 50.25f + round;
        k_sem_reset(control.arrived);
        zassert_true(canServerTransport.sendControl(totalVoltage));
        zassert_ok(k_sem_take(control.arrived, K_SECONDS(1)), "round %d: no control message received", round);
        zassert_true(control.decoded);
        zassert_equal(EXPECT_USER_MODE, control.inUserMode, "thread of the subscription");
        zassert_equal(0x01, control.source, "control message from 0x%x", control.source);
        zassert_true(control.hasVoltage);
        zassert_equal(50.25f + round, control.voltage);
    }
    totalVoltage = 24.0f;
}

/* A multi-frame request to a node that is not there. The first frame goes out, no flow
 * control frame comes back, and the transfer has to time out and let go of its
 * context. There are more rounds than send contexts, so that one which is not let go
 * of shows; the final exchange proves the shared client still works. */
static std::array<uint8_t, 64> unansweredTransportRx;
static std::array<uint8_t, 1024> unansweredTransportTx;
static std::array<uint8_t, 64> unansweredClientRx;
static std::array<uint8_t, 1024> unansweredClientTx;

ZCLIENT_SERVER_TEST(test_multi_frame_request_to_absent_node,
    LargeArray values {};
    for (int round = 0; round < 6; round++) {
        static Shared<ThingSetZephyrCanClientTransport> room;
        Local<ThingSetZephyrCanClientTransport> absentTransport(room, [] {
            return ThingSetZephyrCanClientTransport(clientInterface, 0x55, unansweredTransportRx,
                                                    unansweredTransportTx);
        });
        ThingSetClient absentClient(*absentTransport, unansweredClientRx, unansweredClientTx);
        zassert_true(absentClient.connect());
        int64_t start = k_uptime_get();
        auto absentResult = absentClient.update(0x400, values);
        int elapsed = (int)(k_uptime_get() - start);
        LOG_INF("round %d: result.code: 0x%x after %d ms", round, absentResult.code(), elapsed);
        zassert_false(absentResult.success(), "update of an absent node must not succeed");
        zassert_true(elapsed >= 900 && elapsed <= 1500, "round %d: gave up after %d ms", round, elapsed);
    }

    int value;
    auto result = client.exec(0x1000, &value, 2, 3);
    zassert_true(result.success(), "shared client must still work");
    zassert_equal(5, value);
)

/* The tests of a bus on which nobody acknowledges anything need a real CAN controller
 * that can be taken out of loopback mode, with nothing else connected to it. */
#define HAS_REAL_CONTROLLER (!DT_NODE_HAS_COMPAT(DT_CHOSEN(zephyr_canbus), zephyr_can_loopback))

/* Puts the controllers on the bus: by itself and talking to itself, or with the other */
static void startBus()
{
    can_mode_t mode = TWO_CONTROLLERS ? CAN_MODE_FD : (CAN_MODE_LOOPBACK | CAN_MODE_FD);

    zassert_ok(can_set_mode(canDevice, mode));
    zassert_ok(can_start(canDevice));
    if (TWO_CONTROLLERS) {
        zassert_ok(can_set_mode(serverCanDevice, mode));
        zassert_ok(can_start(serverCanDevice));
    }
}

#if HAS_REAL_CONTROLLER
/* Leaves a controller with nobody to acknowledge what it sends: a frame is retransmitted
 * for ever. By itself, it stops talking to itself; with another, the other is stopped. */
static void leaveUnacknowledged(const struct device *sender)
{
    if (TWO_CONTROLLERS) {
        zassert_ok(can_stop(sender == canDevice ? serverCanDevice : canDevice));
    }
    else {
        zassert_ok(can_stop(canDevice));
        zassert_ok(can_set_mode(canDevice, CAN_MODE_FD));
        zassert_ok(can_start(canDevice));
    }
}

static void restoreBus()
{
    /* stopping fails the frame that is stuck; those waiting behind it then fail at
     * once, which they are given the time to do before the controller is restarted */
    (void)can_stop(canDevice);
    (void)can_stop(serverCanDevice);
    k_sleep(K_MSEC(100));
    startBus();
}

/* Requests on a bus where nothing is acknowledged must fail rather than hang, and must
 * not cost anything for good: once the bus is back, an exchange works again. The
 * multi-frame requests time out waiting for flow control while their first frame is
 * still waiting to go out; there are more of them than there are send contexts. */
ZCLIENT_SERVER_TEST(test_requests_without_acknowledgement,
    leaveUnacknowledged(canDevice);

    int value;
    int64_t start = k_uptime_get();
    auto dead = client.exec(0x1000, &value, 2, 3);
    LOG_INF("single frame: result.code: 0x%x after %d ms", dead.code(), (int)(k_uptime_get() - start));
    zassert_false(dead.success(), "exec must not succeed on a dead bus");

    LargeArray values {};
    for (int round = 0; round < 6; round++) {
        start = k_uptime_get();
        auto unsent = client.update(0x400, values);
        LOG_INF("round %d: result.code: 0x%x after %d ms", round, unsent.code(), (int)(k_uptime_get() - start));
        zassert_false(unsent.success(), "update must not succeed on a dead bus");
    }

    restoreBus();

    auto result = client.exec(0x1000, &value, 2, 3);
    zassert_true(result.success(), "exchange must work again once the bus is back");
    zassert_equal(5, value);
    for (size_t i = 0; i < values.size(); i++) {
        values[i] = 1.5f * i;
    }
    auto updated = client.update(0x400, values);
    zassert_true(updated.success(), "multi-frame exchange must work again once the bus is back");
)
#else
ZTEST_USER(ZephyrClientServer, test_requests_without_acknowledgement)
{
    ztest_test_skip();
}
#endif

/* Address claim. The tests play another node with raw frames; its EUI has to differ
 * from ours, or its claims are taken for our own and ignored. */
static const uint8_t otherEui[8] = { 0xDE, 0xAD, 0xBE, 0xEF, 0x01, 0x02, 0x03, 0x04 };

static void sendRawOn(const struct device *device, const Can::CanID &id, const uint8_t *data, uint8_t length)
{
    can_frame frame = {};
    frame.id = id;
    frame.flags = CAN_FRAME_IDE | CAN_FRAME_FDF;
    frame.dlc = can_bytes_to_dlc(length);
    if (length > 0) {
        memcpy(frame.data, data, length);
    }
    zassert_ok(can_send(device, &frame, K_MSEC(100), nullptr, nullptr));
}

static void sendRaw(const Can::CanID &id, const uint8_t *data, uint8_t length)
{
    sendRawOn(canDevice, id, data, length);
}

static Can::CanID claimOf(uint8_t address)
{
    return Can::CanID()
        .setSource(address)
        .setTarget(Can::CanID::broadcastAddress)
        .setMessageType(Can::MessageType::network)
        .setMessagePriority(Can::MessagePriority::networkManagement);
}

/* A real controller hands a frame to the first filter that matches it and to no other.
 * The tests' own filters and interfaces therefore have to be there before the two
 * interfaces of the suite bind: see testSetup. */
CAN_MSGQ_DEFINE(claimFrames, 4);
static int claimFramesFilterId = -1;
static uint8_t latecomerAddress = Can::CanID::broadcastAddress;

/* A node that asks whether our address is free is told that it is not */
ZTEST_USER(ZephyrClientServer, test_address_is_defended)
{
    int filterId = claimFramesFilterId;
    zassert_true(filterId >= 0, "no filter for the test: %d", filterId);
    claimFramesFilterId = -1;
    k_msgq_purge(&claimFrames);

    sendRaw(Can::CanID()
                .setSource(Can::CanID::anonymousAddress)
                .setTarget(0x01)
                .setRandomElement(0x5A)
                .setMessageType(Can::MessageType::network)
                .setMessagePriority(Can::MessagePriority::networkManagement),
            nullptr, 0);

    can_frame frame;
    int result = k_msgq_get(&claimFrames, &frame, K_MSEC(500));
    can_remove_rx_filter(canDevice, filterId);
    zassert_ok(result, "the server interface did not assert its claim to 0x01");
    zassert_equal(8, can_dlc_to_bytes(frame.dlc));
}

/* The claims of other nodes are passed on to whoever asked to hear of them */
static std::atomic<int> claimsHeard;
static std::atomic<int> claimHeardFrom;
static std::atomic<bool> claimHeardInUserMode;

ZTEST_USER(ZephyrClientServer, test_address_claims_are_reported)
{
    claimsHeard = 0;
    claimHeardFrom = 0;
    auto heard = [](const uint8_t *eui, uint8_t address) {
        if (memcmp(eui, otherEui, sizeof(otherEui)) == 0) {
            claimHeardFrom = address;
            claimHeardInUserMode = k_is_user_context();
            claimsHeard++;
        }
    };
    /* a controller hands a frame to one filter only; which of the two is its business */
    serverInterface.setAddressClaimCallback(heard);
    clientInterface.setAddressClaimCallback(heard);

    sendRaw(claimOf(0x44), otherEui, sizeof(otherEui));
    for (int i = 0; i < 50 && claimsHeard == 0; i++) {
        k_sleep(K_MSEC(10));
    }
    serverInterface.setAddressClaimCallback(nullptr);
    clientInterface.setAddressClaimCallback(nullptr);

    zassert_true(claimsHeard > 0, "the claim of another node was not reported");
    zassert_equal(0x44, claimHeardFrom.load());
    zassert_equal(EXPECT_USER_MODE, claimHeardInUserMode.load(), "receiver thread");
}

/* An interface that wants an address which another node holds takes another. It is the
 * setup that binds it, while another node keeps claiming 0x30: see testSetup. */
K_THREAD_STACK_DEFINE(otherNodeStack, 2048);
static __noinit k_thread otherNodeThread;
static std::atomic<bool> otherNodeStop;

static void bindLatecomer()
{
    otherNodeStop = false;
    k_thread_create(
        &otherNodeThread, otherNodeStack, K_THREAD_STACK_SIZEOF(otherNodeStack),
        [](void *, void *, void *) {
            while (!otherNodeStop) {
                sendRaw(claimOf(0x30), otherEui, sizeof(otherEui));
                k_sleep(K_MSEC(50));
            }
        },
        nullptr, nullptr, nullptr, 2, K_USER | K_INHERIT_PERMS, K_NO_WAIT);

    {
        /* the claims it hears are handed to it by the receiver thread; it hears those of
         * the other node, which are sent from the controller of the client */
        static Shared<ThingSetZephyrCanInterface> room;
        Local<ThingSetZephyrCanInterface> latecomer(room, [] { return ThingSetZephyrCanInterface(serverCanDevice); });
        if (latecomer->bind(0x30)) {
            latecomerAddress = latecomer->getNodeAddress();
        }
    }
    otherNodeStop = true;
    k_thread_join(&otherNodeThread, K_FOREVER);
}

ZTEST_USER(ZephyrClientServer, test_address_conflict)
{
    LOG_INF("latecomer bound to 0x%x", latecomerAddress);
    zassert_not_equal(Can::CanID::broadcastAddress, latecomerAddress, "did not bind at all");
    zassert_not_equal(0x30, latecomerAddress, "bound to an address that another node holds");
}

/* A subscription can be given up: its thread ends and what it used is free for the
 * next one. More rounds than there are subscriptions to be had at once. */
K_SEM_DEFINE(lifecycleReport, 0, 1);

ZTEST_USER(ZephyrClientServer, test_subscription_lifecycle)
{
    auto server = ThingSetServerBuilder::build(canServerTransport);
    k_sem_reset(&lifecycleReport);

    for (int round = 0; round < CONFIG_THINGSET_PLUS_PLUS_CAN_MAX_SUBSCRIPTIONS + 2; round++) {
        bool subscribed;
        int arrived;
        {
            /* it is the subscription's own thread that listens */
            static Shared<ThingSetZephyrCanSubscriptionTransport> room;
            Local<ThingSetZephyrCanSubscriptionTransport> subscription(
                room, [] { return ThingSetZephyrCanSubscriptionTransport(clientInterface); });
            subscribed = subscription->subscribe([](auto &, auto &) { k_sem_give(&lifecycleReport); });
            k_sem_reset(&lifecycleReport);
            totalVoltage = 70.0f + round;
            bool published = subscribed && server.publish(totalVoltage);
            arrived = published ? k_sem_take(&lifecycleReport, K_SECONDS(1)) : -1;
        }
        zassert_true(subscribed, "round %d: could not subscribe", round);
        zassert_ok(arrived, "round %d: no report received", round);
    }

    /* nobody is listening any more, which must do no harm */
    zassert_true(server.publish(totalVoltage));
    k_sleep(K_MSEC(50));
    totalVoltage = 24.0f;
}

/* A subscription keeps a decoder, from the heap, for each node that it hears from. One
 * that is given up has to give them back: enough rounds for the heap to run out if it
 * does not (where the heap has a size: see CONFIG_COMMON_LIBC_MALLOC_ARENA_SIZE). */
ZTEST_USER(ZephyrClientServer, test_subscriptions_give_memory_back)
{
    auto server = ThingSetServerBuilder::build(canServerTransport);

    for (int round = 0; round < 60; round++) {
        static Shared<ThingSetZephyrCanSubscriptionTransport> room;
        Local<ThingSetZephyrCanSubscriptionTransport> subscription(
            room, [] { return ThingSetZephyrCanSubscriptionTransport(clientInterface); });
        k_sem_reset(&lifecycleReport);
        zassert_true(subscription->subscribe([](auto &, auto &) { k_sem_give(&lifecycleReport); }),
                     "round %d: could not subscribe", round);
        zassert_true(server.publish(totalVoltage), "round %d: could not publish", round);
        zassert_ok(k_sem_take(&lifecycleReport, K_SECONDS(1)), "round %d: no report received", round);
    }
}

/* What a subscription is doing with a report when it is given up, it finishes: its
 * thread is not cut short, which would leave whatever the callback holds held. */
static std::atomic<bool> slowCallbackStarted;
static std::atomic<bool> slowCallbackFinished;

ZTEST_USER(ZephyrClientServer, test_subscription_finishes_what_it_is_doing)
{
    auto server = ThingSetServerBuilder::build(canServerTransport);
    slowCallbackStarted = false;
    slowCallbackFinished = false;
    {
        static Shared<ThingSetZephyrCanSubscriptionTransport> room;
        Local<ThingSetZephyrCanSubscriptionTransport> subscription(
            room, [] { return ThingSetZephyrCanSubscriptionTransport(clientInterface); });
        zassert_true(subscription->subscribe([](auto &, auto &) {
            slowCallbackStarted = true;
            k_sleep(K_MSEC(100));
            slowCallbackFinished = true;
        }));
        zassert_true(server.publish(totalVoltage));
        for (int i = 0; i < 50 && !slowCallbackStarted; i++) {
            k_sleep(K_MSEC(1));
        }
        zassert_true(slowCallbackStarted.load(), "no report received");
        zassert_false(slowCallbackFinished.load());
    }
    zassert_true(slowCallbackFinished.load(), "the callback was cut short");
}

/* Transport lifecycle: repeatedly create a client to a node that never
 * answers, let the request time out, and destroy the transport. Historically
 * in-flight context handling could leak send contexts from a 4-deep slab and
 * left timers/work items pointing at destroyed (stack-allocated) transports.
 * Six cycles (> slab depth) surface a reintroduced leak as ISOTP_NO_CTX_LEFT,
 * and the final exchange proves the shared client still works. */
ZCLIENT_SERVER_TEST(test_client_lifecycle_absent_node,
    for (int i = 0; i < 6; i++) {
        static std::array<uint8_t, 64> transportRx;
        static std::array<uint8_t, 64> transportTx;
        static std::array<uint8_t, 64> absentClientRx;
        static std::array<uint8_t, 64> absentClientTx;
        static Shared<ThingSetZephyrCanClientTransport> room;
        Local<ThingSetZephyrCanClientTransport> absentTransport(room, [] {
            return ThingSetZephyrCanClientTransport(clientInterface, 0x55, transportRx, transportTx);
        });
        ThingSetClient absentClient(*absentTransport, absentClientRx, absentClientTx);
        zassert_true(absentClient.connect());
        int sum;
        auto absentResult = absentClient.exec(0x1000, &sum, 1, 2);
        zassert_false(absentResult.success(), "exec to an absent node must not succeed");
    }

    int value;
    auto result = client.exec(0x1000, &value, 2, 3);
    zassert_true(result.success(), "shared client must still work after lifecycle churn");
    zassert_equal(5, value);
)

/* Response cross-talk: RR client filters historically masked out the source
 * address, so every client on a shared interface matched every peer's
 * responses (first-match-wins on real hardware silently starved the loser).
 * A client bound to a silent peer must not observe responses addressed to
 * another client. */
ZCLIENT_SERVER_TEST(test_no_response_crosstalk_between_clients,
    static std::array<uint8_t, 64> transportRx;
    static std::array<uint8_t, 64> transportTx;
    static std::array<uint8_t, 64> silentClientRx;
    static std::array<uint8_t, 64> silentClientTx;
    static Shared<ThingSetZephyrCanClientTransport> room;
    Local<ThingSetZephyrCanClientTransport> silentTransport(room, [] {
        return ThingSetZephyrCanClientTransport(clientInterface, 0x55, transportRx, transportTx);
    });
    ThingSetClient silentClient(*silentTransport, silentClientRx, silentClientTx);
    zassert_true(silentClient.connect());

    /* a full exchange with the real server crosses the bus */
    int value;
    auto result = client.exec(0x1000, &value, 2, 3);
    zassert_true(result.success());
    zassert_equal(5, value);

    /* the silent-peer client must not have captured that response: its own
     * request must time out rather than return the stray reply */
    int sum;
    auto silentResult = silentClient.exec(0x1000, &sum, 1, 2);
    zassert_false(silentResult.success(),
                  "client bound to a silent peer must not see another client's response");
)

/* connect() historically could not fail: isotp_fast_bind ignored the result
 * of can_add_rx_filter, so a full filter table was reported as a successful
 * bind and every subsequent exchange timed out. Exhaust the controller's RX
 * filters and check that connect() now fails -- and recovers once filters
 * are freed. */
ZTEST_USER(ZephyrClientServer, test_connect_fails_when_filters_exhausted)
{
    struct can_filter filter = {
        .id = 0x100,
        .mask = CAN_EXT_ID_MASK,
        .flags = CAN_FILTER_IDE,
    };
    int filterIds[128];
    int count = 0;

    while (count < (int)ARRAY_SIZE(filterIds)) {
        /* nothing is sent that passes them: the queue is only what a filter has to have */
        int id = can_add_rx_filter_msgq(canDevice, &claimFrames, &filter);
        if (id < 0) {
            break;
        }
        filterIds[count++] = id;
    }
    zassert_true(count < (int)ARRAY_SIZE(filterIds), "expected to exhaust CAN RX filters");

    static std::array<uint8_t, 64> rxBuffer;
    static std::array<uint8_t, 64> txBuffer;
    static Shared<ThingSetZephyrCanClientTransport> room;
    Local<ThingSetZephyrCanClientTransport> transport(
        room, [] { return ThingSetZephyrCanClientTransport(clientInterface, 0x01, rxBuffer, txBuffer); });
    zassert_false(transport->connect(), "connect() must fail with no free RX filters");

    for (int i = 0; i < count; i++) {
        can_remove_rx_filter(canDevice, filterIds[i]);
    }

    zassert_true(transport->connect(), "connect() must succeed again once filters are free");
}

/* An interface cannot claim an address without the filters through which it hears the
 * claims of other nodes. With none to be had, bind() is to fail at once, having sent
 * nothing and kept nothing, so that it can be called again when there are. */
ZTEST_USER(ZephyrClientServer, test_bind_fails_when_filters_exhausted)
{
    struct can_filter filter = {
        .id = 0x100,
        .mask = CAN_EXT_ID_MASK,
        .flags = CAN_FILTER_IDE,
    };
    int filterIds[128];
    int count = 0;

    while (count < (int)ARRAY_SIZE(filterIds)) {
        int id = can_add_rx_filter_msgq(canDevice, &claimFrames, &filter);
        if (id < 0) {
            break;
        }
        filterIds[count++] = id;
    }
    zassert_true(count > 0 && count < (int)ARRAY_SIZE(filterIds), "expected to exhaust CAN RX filters");

    static Shared<ThingSetZephyrCanInterface> room;
    Local<ThingSetZephyrCanInterface> interface(room, [] { return ThingSetZephyrCanInterface(canDevice); });

    /* no filter at all */
    int64_t start = k_uptime_get();
    bool boundWithNone = interface->bind(0x40);
    int elapsed = (int)(k_uptime_get() - start);

    /* one, where two are needed: it must not be kept */
    can_remove_rx_filter(canDevice, filterIds[--count]);
    bool boundWithOne = interface->bind(0x40);
    int kept = can_add_rx_filter_msgq(canDevice, &claimFrames, &filter);
    if (kept >= 0) {
        filterIds[count++] = kept;
    }

    /* the filters are given back before anything is asserted: a test that fails ends there */
    for (int i = 0; i < count; i++) {
        can_remove_rx_filter(canDevice, filterIds[i]);
    }

    zassert_false(boundWithNone, "bind() must fail with no free RX filters");
    zassert_true(elapsed < 100, "bind() took %d ms to fail", elapsed);
    zassert_false(boundWithOne, "bind() must fail with one free RX filter");
    zassert_true(kept >= 0, "bind() kept a filter although it failed");

    zassert_true(interface->bind(0x40), "bind() must succeed once filters are free");
    zassert_equal(0x40, interface->getNodeAddress());
}

/* Gives a thread access to the kernel objects that the tests and the transport use.
 * Runs in supervisor mode. */
static void grantAccess(k_tid_t thread)
{
    const void *const objects[] = {
        &serverThread,   serverStack,      &clientThread,   clientStack,     &otherNodeThread, otherNodeStack,
        &serverStarted,  &serverCompleted, &clientCompleted, &reportArrived, &controlArrived,  &lifecycleReport,
        &claimFrames,
#if TWO_CONTROLLERS
        &burstRequested, &burstCompleted, &peerFrames,
#endif
    };

    zassert_ok(thingset_can_grant_access(canDevice, thread));
    /* once for each controller */
    zassert_ok(thingset_can_grant_access(serverCanDevice, thread));
    for (size_t i = 0; i < ARRAY_SIZE(objects); i++) {
        k_object_access_grant(objects[i], thread);
    }
}

/* Before each test, in the thread of the test, which is yet to leave supervisor mode */
static void grantAccessToTest(void *)
{
    grantAccess(k_current_get());
}

/*
 * The transport starts its threads when it is first used, in the mode of the thread
 * that uses it. The setup functions of the suites are called in supervisor mode, so
 * they hand what they have to do to a thread that is not, as an application does:
 * create the thread, give it access, start it.
 */
static __noinit k_thread setupThread;
K_THREAD_STACK_DEFINE(setupStack, TEST_THREAD_STACK_SIZE);

static void runUnprivileged(void (*function)())
{
#ifdef CONFIG_USERSPACE
    static bool partitionAdded;
    if (!partitionAdded) {
        zassert_ok(k_mem_domain_add_partition(&k_mem_domain_default, &thingset_partition));
        partitionAdded = true;
    }
#endif

    k_thread_create(
        &setupThread, setupStack, K_THREAD_STACK_SIZEOF(setupStack),
        [](void *entry, void *, void *) { ((void (*)())entry)(); }, (void *)function, nullptr, nullptr, 2, K_USER,
        K_FOREVER);
    grantAccess(&setupThread);
    k_thread_start(&setupThread);
    k_thread_join(&setupThread, K_FOREVER);
}

static void bindInterfaces()
{
    // Not allowed until interface is bound to address
    zassert_false(clientInterface.claimAddress());

    startBus();

    /* for test_address_is_defended, which removes it again */
    const can_filter claimFilter = { .id = claimOf(0x01), .mask = CAN_EXT_ID_MASK, .flags = CAN_FILTER_IDE };
    claimFramesFilterId = can_add_rx_filter_msgq(canDevice, &claimFrames, &claimFilter);

    /* for test_address_conflict */
    bindLatecomer();

    zassert_true(serverInterface.bind(0x01));
    zassert_true(clientInterface.bind(0x02));

    // Now we should be able to do this multiple times
    zassert_true(clientInterface.claimAddress());
    zassert_true(clientInterface.claimAddress());
}

#ifdef CONFIG_THINGSET_PLUS_PLUS_TEST_LOAD
/*
 * What matters more than communication in an application: a thread of the highest
 * priority, in supervisor mode, that takes the processor for 3 ms in every 10 ms and
 * does not let go of it meanwhile. It runs from the first setup for as long as there
 * are tests. See load.conf.
 */
#define LOAD_PERIOD_US 10000
#define LOAD_BUSY_US   3000

static __noinit k_thread loadThread;
K_THREAD_STACK_DEFINE(loadStack, 1024);
static std::atomic<uint32_t> loadPeriods;

static void startLoad()
{
    k_thread_create(
        &loadThread, loadStack, K_THREAD_STACK_SIZEOF(loadStack),
        [](void *, void *, void *) {
            while (true) {
                k_busy_wait(LOAD_BUSY_US);
                loadPeriods++;
                k_sleep(K_USEC(LOAD_PERIOD_US - LOAD_BUSY_US));
            }
        },
        nullptr, nullptr, nullptr, K_PRIO_PREEMPT(0), 0, K_NO_WAIT);
    k_thread_name_set(&loadThread, "load");
}

/* Sanity check of the conditions rather than of the transport: without it, a
 * configuration in which the load does not run would pass every other test. */
ZTEST_USER(ZephyrClientServer, test_load_takes_the_processor)
{
    BUILD_ASSERT(CONFIG_NUM_COOP_PRIORITIES == 0, "no thread is to be cooperative");
    BUILD_ASSERT(CONFIG_THINGSET_PLUS_PLUS_CAN_SENDER_THREAD_PRIORITY > 0
                     && CONFIG_THINGSET_PLUS_PLUS_CAN_RECEIVER_THREAD_PRIORITY > 0
                     && CONFIG_THINGSET_PLUS_PLUS_CAN_SUBSCRIPTION_THREAD_PRIORITY > 0
                     && CONFIG_ISOTP_FAST_THREAD_PRIORITY > 0,
                 "the threads of the transport are to be below the load");
    zassert_true(k_thread_priority_get(k_current_get()) > 0, "the tests are to be below the load");

    /* This thread does not give the processor up for 100 ms. The load has to have taken
     * it all the same, and for long enough to be noticed. */
    uint32_t periodsBefore = loadPeriods;
    int64_t start = k_uptime_get();
    int heldUp = 0;
    while (k_uptime_get() - start < 100) {
        /* a clock that a user thread can read */
        int64_t before = k_uptime_ticks();
        k_busy_wait(100);
        if (k_ticks_to_us_floor64(k_uptime_ticks() - before) >= LOAD_BUSY_US / 2) {
            heldUp++;
        }
    }
    int periods = (int)(loadPeriods - periodsBefore);

    LOG_INF("in 100 ms the load ran %d times and held this thread up %d times", periods, heldUp);
    /* about ten times on a microcontroller; fewer where time is simulated */
    zassert_true(periods >= 3, "the load ran %d times", periods);
    zassert_true(heldUp >= 3, "the load held this thread up %d times", heldUp);
}
#endif // CONFIG_THINGSET_PLUS_PLUS_TEST_LOAD

#if TWO_CONTROLLERS
static void startBurstThread();
#endif

static void *testSetup(void)
{
#ifdef CONFIG_THINGSET_PLUS_PLUS_TEST_LOAD
    startLoad();
#endif
#if TWO_CONTROLLERS
    startBurstThread();
#endif
    runUnprivileged(bindInterfaces);
    return nullptr;
}

ZTEST_SUITE(ZephyrClientServer, NULL, testSetup, grantAccessToTest, NULL, NULL);

/* Publishing on a bus where nothing is acknowledged must fail, after the time allowed
 * for a report frame, rather than block. More reports than can wait at once. */
ZTEST_USER(ZephyrReports, test_report_fails_without_acknowledgement)
{
#if HAS_REAL_CONTROLLER
    auto server = ThingSetServerBuilder::build(canServerTransport);
    leaveUnacknowledged(serverCanDevice);

    for (int round = 0; round < 8; round++) {
        int64_t start = k_uptime_get();
        bool published = server.publish(totalVoltage);
        int elapsed = (int)(k_uptime_get() - start);
        LOG_INF("round %d: publish returned %d after %d ms", round, published, elapsed);
        zassert_false(published, "round %d: publish must not succeed on a dead bus", round);
        zassert_true(elapsed <= CONFIG_THINGSET_PLUS_PLUS_CAN_REPORT_SEND_TIMEOUT + 20,
                     "round %d: publish took %d ms", round, elapsed);
    }

    restoreBus();

    k_sem_reset(report.arrived);
    totalVoltage = 61.5f;
    zassert_true(server.publish(totalVoltage), "publish must work again once the bus is back");
    zassert_ok(k_sem_take(report.arrived, K_SECONDS(1)));
    zassert_equal(61.5f, report.voltage);
    totalVoltage = 24.0f;
#else
    ztest_test_skip();
#endif
}

/* A subscription keeps a decoder, from the heap, for each node that it hears from. If
 * there is no memory for another, the node is not heard, and that is all: nothing ends,
 * and the node is heard once there is memory again. The heap can only be used up where
 * it has a size of its own, which it has with user mode. */
#if defined(CONFIG_COMMON_LIBC_MALLOC_ARENA_SIZE) && CONFIG_COMMON_LIBC_MALLOC_ARENA_SIZE > 0
#define HEAP_CAN_BE_USED_UP 1
static void *heapBlocks[CONFIG_COMMON_LIBC_MALLOC_ARENA_SIZE / 16];
#endif

ZTEST_USER(ZephyrReports, test_report_from_node_there_is_no_memory_for)
{
    /* a report in one frame from a node that has not been heard before: subset 0, { 1: 2 } */
    const uint8_t payload[] = { 0x00, 0xA1, 0x01, 0x02 };
    const Can::CanID newNode = Can::CanID()
                                   .setMessagePriority(Can::MessagePriority::reportLow)
                                   .setMessageType(Can::MessageType::multiFrameReport)
                                   .setMultiFrameMessageType(Can::MultiFrameMessageType::single)
                                   .setSequenceNumber(0)
                                   .setSource(0x77);

#ifdef HEAP_CAN_BE_USED_UP
    size_t blocks = 0;
    for (size_t size : { 1024, 256, 64, 16, 8 }) {
        while (blocks < ARRAY_SIZE(heapBlocks) && (heapBlocks[blocks] = malloc(size)) != nullptr) {
            blocks++;
        }
    }
    zassert_true(blocks < ARRAY_SIZE(heapBlocks), "the heap was not used up");

    k_sem_reset(report.arrived);
    sendRawOn(serverCanDevice, newNode, payload, sizeof(payload));
    int heard = k_sem_take(report.arrived, K_MSEC(200));

    while (blocks > 0) {
        free(heapBlocks[--blocks]);
    }
    zassert_not_equal(0, heard, "a report was decoded without memory for a decoder");
#endif

    k_sem_reset(report.arrived);
    sendRawOn(serverCanDevice, newNode, payload, sizeof(payload));
    zassert_ok(k_sem_take(report.arrived, K_SECONDS(1)), "no report received from the new node");
    zassert_equal(0x77, report.source, "report from 0x%x", report.source);

    /* and from the node that was being heard all along */
    auto server = ThingSetServerBuilder::build(canServerTransport);
    k_sem_reset(report.arrived);
    zassert_true(server.publish(totalVoltage));
    zassert_ok(k_sem_take(report.arrived, K_SECONDS(1)), "no report received from the first node");
    zassert_equal(0x01, report.source, "report from 0x%x", report.source);
}

/*
 * What arrives while the threads of the transport cannot run: something of a higher
 * priority has the processor, and the node that sends does not wait for it. It takes a
 * second controller to send what the first cannot keep up with: a thread of the
 * highest priority sends the frames it is given from one controller, and does not let
 * go of the processor until the last of them has gone.
 */
#if TWO_CONTROLLERS
static can_frame burstFrames[24];
static size_t burstLength;
static const struct device *burstDevice;
/* what the sender leaves between two frames, if the receiver asks for it */
static unsigned int burstGapMicroseconds;
static volatile unsigned int burstPeerFramesMeanwhile;
static volatile bool burstFramePending;
static volatile int burstSendError;
static volatile int burstResult;
static volatile unsigned int burstReportsDeliveredMeanwhile;
static volatile unsigned int burstMicroseconds;

/* Keeps the frames of what is published, as coming from another node */
class RecordingServerTransport : public ThingSetZephyrCanServerTransport
{
public:
    using ThingSetZephyrCanServerTransport::ThingSetZephyrCanServerTransport;

protected:
    bool doPublish(const Can::CanID &id, uint8_t *buffer, size_t length) override
    {
        if (burstLength >= ARRAY_SIZE(burstFrames) || length > CAN_MAX_DLEN) {
            return false;
        }
        Can::CanID fromOtherNode(id);
        fromOtherNode.setSource(0x66);
        CanFrame frame(fromOtherNode);
        memcpy(frame.getData(), buffer, length);
        frame.setLength(length);
        frame.setFd(true);
        burstFrames[burstLength++] = *frame.getFrame();
        return true;
    }
};

static std::array<uint8_t, 64> recordingRxBuffer;
static std::array<uint8_t, 1024> recordingTxBuffer;
static RecordingServerTransport recordingTransport(serverInterface, recordingRxBuffer, recordingTxBuffer);

/* In supervisor mode, at the highest priority; started by the setup of the suite */
static __noinit k_thread burstThread;
K_THREAD_STACK_DEFINE(burstStack, 1024);

static void sendBursts(void *, void *, void *)
{
    while (true) {
        k_sem_take(&burstRequested, K_FOREVER);

        int result = 0;
        int64_t start = k_uptime_ticks();
        for (size_t i = 0; i < burstLength && result == 0; i++) {
            burstFramePending = true;
            result = can_send(
                burstDevice, &burstFrames[i], K_NO_WAIT,
                [](const struct device *, int error, void *) {
                    burstSendError = error;
                    burstFramePending = false;
                },
                nullptr);
            /* not a wait that lets another thread run; 20 ms is far longer than a frame takes */
            for (int waited = 0; result == 0 && burstFramePending; waited += 20) {
                if (waited > 20000) {
                    result = -ETIMEDOUT;
                }
                k_busy_wait(20);
            }
            if (result == 0) {
                result = burstSendError;
            }
            k_busy_wait(burstGapMicroseconds);
        }
        /* a frame has been received by the time it has been acknowledged */
        burstReportsDeliveredMeanwhile = k_sem_count_get(&reportArrived);
        burstPeerFramesMeanwhile = k_msgq_num_used_get(&peerFrames);
        burstMicroseconds = (unsigned int)k_ticks_to_us_floor64(k_uptime_ticks() - start);
        burstResult = result;
        k_sem_give(&burstCompleted);
    }
}

static void startBurstThread()
{
    static bool started;
    if (started) {
        return;
    }
    started = true;
    k_thread_create(&burstThread, burstStack, K_THREAD_STACK_SIZEOF(burstStack), sendBursts, nullptr, nullptr, nullptr,
                    K_PRIO_PREEMPT(0), 0, K_NO_WAIT);
    k_thread_name_set(&burstThread, "burst");
}

/*
 * Reports. The frames wait in the queue of the subscription, which has room for
 * CONFIG_THINGSET_PLUS_PLUS_CAN_SUBSCRIPTION_QUEUE_DEPTH of them: a report of no more
 * frames than that is received once the thread runs again, and one of more is lost, at
 * no cost to those that follow. The reports are encoded as a server encodes them, the
 * frames kept and not sent, and then sent from the controller of the server.
 */

/* Sends what has been recorded while the subscription cannot run, and says how many
 * frames that was */
static size_t sendWhileSubscriptionIsHeldOff()
{
    burstDevice = serverCanDevice;
    burstGapMicroseconds = 0;
    k_sem_reset(report.arrived);
    k_sem_give(&burstRequested);
    zassert_ok(k_sem_take(&burstCompleted, K_SECONDS(2)), "the frames were not sent");
    zassert_ok(burstResult, "frame not sent: %d", burstResult);
    zassert_equal(0, burstReportsDeliveredMeanwhile, "the subscription ran while the frames were being sent");
    return burstLength;
}

ZTEST_USER(ZephyrReports, test_reports_that_arrive_while_subscription_is_held_off)
{
    auto recorder = ThingSetServerBuilder::build(recordingTransport);
    const size_t room = CONFIG_THINGSET_PLUS_PLUS_CAN_SUBSCRIPTION_QUEUE_DEPTH;

    /* a report that the queue has room for */
    for (size_t i = 0; i < mediumArray.size(); i++) {
        mediumArray[i] = 0.75f * i;
    }
    burstLength = 0;
    zassert_true(recorder.publish(mediumArray));
    zassert_true(burstLength > 1 && burstLength <= room, "a report of %d frames does not test this", (int)burstLength);
    size_t frames = sendWhileSubscriptionIsHeldOff();
    zassert_ok(k_sem_take(report.arrived, K_SECONDS(1)), "report of %d frames not received", (int)frames);
    LOG_INF("report of %d frames received after its subscription was held off for %u us", (int)frames,
            burstMicroseconds);
    zassert_true(report.decoded);
    zassert_equal(0x66, report.source, "report from 0x%x", report.source);
    zassert_true(report.hasMediumArray);
    for (size_t i = 0; i < report.mediumArray.size(); i++) {
        zassert_equal(0.75f * i, report.mediumArray[i], "element %d differs", (int)i);
    }

    /* one that fills it, if the large array makes such a report */
    for (size_t i = 0; i < largeArray.size(); i++) {
        largeArray[i] = 0.375f * i;
    }
    burstLength = 0;
    zassert_true(recorder.publish(largeArray));
    if (burstLength == room) {
        frames = sendWhileSubscriptionIsHeldOff();
        zassert_ok(k_sem_take(report.arrived, K_SECONDS(1)), "report of %d frames not received", (int)frames);
        LOG_INF("report of %d frames received after its subscription was held off for %u us", (int)frames,
                burstMicroseconds);
        zassert_true(report.decoded);
        zassert_true(report.hasArray);
        for (size_t i = 0; i < report.array.size(); i++) {
            zassert_equal(0.375f * i, report.array[i], "element %d differs", (int)i);
        }
    }

    /* one that it has no room for: lost, and nothing is made of what did get through */
    burstLength = 0;
    zassert_true(recorder.publish(largeArray, mediumArray));
    zassert_true(burstLength > room, "a report of %d frames does not test this", (int)burstLength);
    frames = sendWhileSubscriptionIsHeldOff();
    zassert_not_equal(0, k_sem_take(report.arrived, K_MSEC(300)), "report of %d frames received whole", (int)frames);
    LOG_INF("report of %d frames lost, held off for %u us: %d is all that its subscription keeps", (int)frames,
            burstMicroseconds, (int)room);

    /* and the next from the same node is received as if nothing had happened */
    totalVoltage = 77.5f;
    burstLength = 0;
    zassert_true(recorder.publish(totalVoltage));
    sendWhileSubscriptionIsHeldOff();
    zassert_ok(k_sem_take(report.arrived, K_SECONDS(1)), "no report received after the one that was lost");
    zassert_true(report.decoded);
    zassert_equal(0x66, report.source, "report from 0x%x", report.source);
    zassert_true(report.hasVoltage);
    zassert_equal(77.5f, report.voltage);
    totalVoltage = 24.0f;
}

/*
 * Requests. A request of more than one frame is sent in blocks, of as many frames as
 * the receiver says it will take, with the receiver's leave before each (ISO-TP flow
 * control). A block that arrives while the ISO-TP thread cannot run waits in the queue
 * of the binding, which has room for CONFIG_ISOTP_FAST_RX_QUEUE_DEPTH frames: more
 * than a block, so nothing is lost.
 *
 * The node that sends is played here, frame by frame, from the controller of the
 * client: an update of the large array, as a client encodes it.
 */
static can_frame isotpFrame(const Can::CanID &id, const uint8_t *bytes, size_t count)
{
    can_frame frame = {};
    frame.id = id;
    frame.flags = CAN_FRAME_IDE | CAN_FRAME_FDF;
    frame.dlc = can_bytes_to_dlc(count);
    /* a frame is of certain lengths only: the rest is padding */
    memset(frame.data, 0xCC, can_dlc_to_bytes(frame.dlc));
    memcpy(frame.data, bytes, count);
    return frame;
}

static void requestWhileIsotpIsHeldOff()
{
    const size_t firstFrameData = CAN_MAX_DLEN - 2;
    const size_t nextFrameData = CAN_MAX_DLEN - 1;
    const Can::CanID toServer = Can::CanID()
                                    .setMessageType(Can::MessageType::requestResponse)
                                    .setMessagePriority(Can::MessagePriority::channel)
                                    .setTarget(0x01)
                                    .setSource(0x66);
    const Can::CanID fromServer = Can::CanID()
                                      .setMessageType(Can::MessageType::requestResponse)
                                      .setMessagePriority(Can::MessagePriority::channel)
                                      .setTarget(0x66)
                                      .setSource(0x01);

    /* update (0x07) of the root (0x00) with { 0x400: [ 150 floats ] } */
    static uint8_t request[8 + 5 * std::tuple_size<LargeArray>::value];
    const uint8_t header[] = { 0x07, 0x00, 0xA1, 0x19, 0x04, 0x00, 0x98, (uint8_t)largeArray.size() };
    size_t length = sizeof(header);
    memcpy(request, header, sizeof(header));
    for (size_t i = 0; i < largeArray.size(); i++) {
        float value = 0.625f * i;
        uint32_t bits;
        memcpy(&bits, &value, sizeof(bits));
        request[length++] = 0xFA;
        sys_put_be32(bits, &request[length]);
        length += sizeof(bits);
    }

    /* what the server sends to this node: its leave to send, and the response */
    k_msgq_purge(&peerFrames);
    const can_filter filter = { .id = fromServer, .mask = CAN_EXT_ID_MASK, .flags = CAN_FILTER_IDE };
    int filterId = can_add_rx_filter_msgq(canDevice, &peerFrames, &filter);
    zassert_true(filterId >= 0, "no filter for the test: %d", filterId);

    /* the first frame says how long the message is */
    uint8_t bytes[CAN_MAX_DLEN] = { (uint8_t)(0x10 | (length >> 8)), (uint8_t)length };
    memcpy(&bytes[2], request, firstFrameData);
    can_frame frame = isotpFrame(toServer, bytes, sizeof(bytes));
    int sendResult = can_send(canDevice, &frame, K_MSEC(100), nullptr, nullptr);
    size_t sent = firstFrameData;
    uint8_t sequenceNumber = 1;
    int blocks = 0;
    const char *failure = sendResult == 0 ? nullptr : "the first frame was not sent";

    while (failure == nullptr && sent < length) {
        /* leave to send: so many frames, so far apart */
        if (k_msgq_get(&peerFrames, &frame, K_MSEC(500)) != 0 || (frame.data[0] & 0xF0) != 0x30) {
            failure = "no leave to send the next block";
            break;
        }
        if ((frame.data[0] & 0x0F) != 0) {
            failure = "the server would not take the message";
            break;
        }
        uint8_t blockSize = frame.data[1];
        uint8_t separation = frame.data[2];

        burstLength = 0;
        while (sent < length && (blockSize == 0 || burstLength < blockSize) && burstLength < ARRAY_SIZE(burstFrames)) {
            size_t count = MIN(nextFrameData, length - sent);
            bytes[0] = 0x20 | (sequenceNumber++ & 0x0F);
            memcpy(&bytes[1], &request[sent], count);
            burstFrames[burstLength++] = isotpFrame(toServer, bytes, 1 + count);
            sent += count;
        }
        burstDevice = canDevice;
        /* milliseconds up to 127; 0xF1 to 0xF9 are hundreds of microseconds */
        burstGapMicroseconds = separation <= 0x7F ? separation * 1000U : (separation - 0xF0U) * 100U;
        k_sem_give(&burstRequested);
        if (k_sem_take(&burstCompleted, K_SECONDS(2)) != 0 || burstResult != 0) {
            failure = "a block was not sent";
            break;
        }
        if (burstPeerFramesMeanwhile != 0) {
            failure = "the server answered while the block was being sent: ISO-TP was not held off";
            break;
        }
        blocks++;
        LOG_INF("block of %d frames sent while ISO-TP was held off for %u us", (int)burstLength, burstMicroseconds);
    }

    /* the response, in a single frame */
    int responded = failure == nullptr ? k_msgq_get(&peerFrames, &frame, K_SECONDS(1)) : -1;
    can_remove_rx_filter(canDevice, filterId);
    /* The response is here before the server has been told that it went out. Let it be
     * told: a server that is taken down in the middle of sending says so in the log. */
    k_sleep(K_MSEC(50));

    zassert_is_null(failure, "%s", failure);
    zassert_true(blocks >= 2, "the request was sent in %d blocks, which does not test this", blocks);
    zassert_ok(responded, "no response to the request");
    const uint8_t *response = frame.data[0] == 0 ? &frame.data[2] : &frame.data[1];
    zassert_equal(ThingSetStatusCode::changed, response[0], "status 0x%x", response[0]);
    for (size_t i = 0; i < largeArray.size(); i++) {
        zassert_equal(0.625f * i, largeArray[i], "element %d differs", (int)i);
    }
}

ZCLIENT_SERVER_TEST(test_request_that_arrives_while_isotp_is_held_off,
    requestWhileIsotpIsHeldOff();
)
#else
ZTEST_USER(ZephyrReports, test_reports_that_arrive_while_subscription_is_held_off)
{
    ztest_test_skip();
}

ZTEST_USER(ZephyrClientServer, test_request_that_arrives_while_isotp_is_held_off)
{
    ztest_test_skip();
}
#endif // TWO_CONTROLLERS

/* Each subscription holds a hardware RX filter for good, and a controller may have as
 * few as eight (STM32H7 FDCAN, extended IDs), which the interfaces, the server and the
 * client tests above already need. Hence a suite of their own: suites run in
 * alphabetical order, so this one subscribes after the client transports have gone. */
static void subscribe()
{
    zassert_true(reportSubscription.subscribe([](auto &sender, auto &decoder) { receive(report, sender, decoder); }));
    zassert_true(controlSubscription.subscribe([](auto &sender, auto &decoder) { receive(control, sender, decoder); }));
}

static void *reportsSetup(void)
{
#if TWO_CONTROLLERS
    startBurstThread();
#endif
    runUnprivileged(subscribe);
    return nullptr;
}

ZTEST_SUITE(ZephyrReports, NULL, reportsSetup, grantAccessToTest, NULL, NULL);
