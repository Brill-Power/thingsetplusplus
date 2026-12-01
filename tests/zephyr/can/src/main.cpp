/*
 * Copyright (c) 2025 Brill Power.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include <zephyr/ztest.h>

#include <thingset++/can/zephyr/ThingSetZephyrCanClientTransport.hpp>
#include <thingset++/can/zephyr/ThingSetZephyrCanServerTransport.hpp>
#include <thingset++/can/zephyr/ThingSetZephyrCanSubscriptionTransport.hpp>
#include <thingset++/ThingSetClient.hpp>
#include <thingset++/ThingSetServer.hpp>
#include <thingset++/ThingSetFunction.hpp>
#include <array>
#include <atomic>

LOG_MODULE_REGISTER(thingsetplusplustest, CONFIG_THINGSET_PLUS_PLUS_LOG_LEVEL);

using namespace ThingSet::Can::Zephyr;
using namespace ThingSet;

static const struct device *canDevice = DEVICE_DT_GET(DT_CHOSEN(zephyr_canbus));

std::array<uint8_t, 1024> serverRxBuffer;
std::array<uint8_t, 1024> serverTxBuffer;
std::array<uint8_t, 1024> clientRxBuffer;
std::array<uint8_t, 1024> clientTxBuffer;
ThingSetZephyrCanInterface serverInterface(canDevice);
ThingSetZephyrCanInterface clientInterface(canDevice);
ThingSetZephyrCanServerTransport canServerTransport(serverInterface, serverRxBuffer, serverTxBuffer);
ThingSetZephyrCanClientTransport canClientTransport(clientInterface, 0x01, clientRxBuffer, clientTxBuffer);

ThingSetReadWriteProperty<float> totalVoltage { 0x300, 0, "totalVoltage", 24.0f };

ThingSetReadWriteProperty<uint32_t, Subset::persisted> identifier { 0x20, 0, "identifier", 1 };

ThingSetUserFunction<0x1000, 0x0, "xAddNumber", int, int, int> doSomething([](auto x, auto y) { return x + y; });

/* Big enough that a message carrying it does not fit in a single ISO-TP frame, nor
 * in a single flow-control block (8 consecutive frames of at most 63 bytes): 150
 * floats encode to 750 bytes, i.e. a first frame and 12 consecutive frames. */
using LargeArray = std::array<float, 150>;
ThingSetReadWriteProperty<LargeArray> largeArray { 0x400, 0, "largeArray" };

#ifdef CONFIG_ARCH_POSIX
#define TEST_THREAD_STACK_SIZE CONFIG_ARCH_POSIX_RECOMMENDED_STACK_SIZE
#else
#define TEST_THREAD_STACK_SIZE 8192
#endif

k_thread serverThread;
K_THREAD_STACK_DEFINE(serverStack, TEST_THREAD_STACK_SIZE);

k_thread clientThread;
K_THREAD_STACK_DEFINE(clientStack, TEST_THREAD_STACK_SIZE);

/* Reports and control messages are received on the same (loopback) bus that they are
 * sent on. The subscriptions are made once, in the setup of the ZephyrReports suite:
 * their listener threads run for as long as the transports exist. */
ThingSetZephyrCanSubscriptionTransport reportSubscription(clientInterface);
ThingSetZephyrCanControlSubscriptionTransport controlSubscription(clientInterface);

struct Received
{
    k_sem arrived;
    uint8_t source;
    bool decoded;
    bool hasVoltage;
    float voltage;
    bool hasArray;
    LargeArray array;
};

static Received report;
static Received control;

/* Decodes into the Received rather than, as ThingSetListener does, into the node
 * with the reported ID: on a single node that is the very property being published. */
static void receive(Received &received, const Can::CanID &sender, ThingSetBinaryDecoder &decoder)
{
    uint16_t subset;
    received.source = sender.getSource();
    received.hasVoltage = false;
    received.hasArray = false;
    received.decoded = decoder.decode(&subset) && decoder.decodeMap<uint16_t>([&](uint16_t &id) {
        if (id == 0x300) {
            received.hasVoltage = true;
            return decoder.decode(&received.voltage);
        }
        if (id == 0x400) {
            received.hasArray = true;
            return decoder.decode(&received.array);
        }
        return false;
    });
    k_sem_give(&received.arrived);
}

k_sem serverStarted;
k_sem serverCompleted;
k_sem clientCompleted;

static void runServer(void *, void *, void *)
{
    LOG_INF("Server starting up");
    auto server = ThingSetServerBuilder::build(canServerTransport);
    server.listen();
    k_sem_give(&serverStarted);
    k_sem_take(&clientCompleted, K_FOREVER);
    LOG_INF("Server shutting down");
    k_sem_give(&serverCompleted);
}

#define CREATE_AND_RUN(thread, stack, function) \
    k_thread_create(&thread, stack, K_THREAD_STACK_SIZEOF(stack), function, NULL, NULL, NULL, 2, 0, K_NO_WAIT);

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
ZTEST(ZephyrClientServer, test_name) \
{ \
    k_sem_init(&serverStarted, 0, 1); \
    k_sem_init(&serverCompleted, 0, 1); \
    k_sem_init(&clientCompleted, 0, 1); \
\
    createAndRunServer(); \
\
    k_sem_take(&serverStarted, K_FOREVER); \
\
    createAndRunClient([](auto, auto, auto) \
    { \
        LOG_INF("Creating client"); \
        std::array<uint8_t, 1024> localRxBuffer; \
        std::array<uint8_t, 1024> localTxBuffer; \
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
ZTEST(ZephyrReports, test_report_round_trip)
{
    auto server = ThingSetServerBuilder::build(canServerTransport);
    for (int round = 0; round < 5; round++) {
        totalVoltage = 30.5f + round;
        k_sem_reset(&report.arrived);
        zassert_true(server.publish(totalVoltage));
        zassert_ok(k_sem_take(&report.arrived, K_SECONDS(1)), "round %d: no report received", round);
        zassert_true(report.decoded);
        zassert_equal(0x01, report.source, "report from 0x%x", report.source);
        zassert_true(report.hasVoltage);
        zassert_false(report.hasArray);
        zassert_equal(30.5f + round, report.voltage);
    }
    totalVoltage = 24.0f;
}

/* A report that is spread over many frames and reassembled by the subscriber */
ZTEST(ZephyrReports, test_report_multi_frame_round_trip)
{
    auto server = ThingSetServerBuilder::build(canServerTransport);
    for (int round = 0; round < 5; round++) {
        for (size_t i = 0; i < largeArray.size(); i++) {
            largeArray[i] = 0.125f * i + round;
        }
        totalVoltage = 40.0f + round;
        k_sem_reset(&report.arrived);
        int64_t start = k_uptime_get();
        zassert_true(server.publish(largeArray, totalVoltage));
        zassert_ok(k_sem_take(&report.arrived, K_SECONDS(2)), "round %d: no report received", round);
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
ZTEST(ZephyrReports, test_control_round_trip)
{
    for (int round = 0; round < 5; round++) {
        totalVoltage = 50.25f + round;
        k_sem_reset(&control.arrived);
        zassert_true(canServerTransport.sendControl(totalVoltage));
        zassert_ok(k_sem_take(&control.arrived, K_SECONDS(1)), "round %d: no control message received", round);
        zassert_true(control.decoded);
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
        ThingSetZephyrCanClientTransport absentTransport(clientInterface, 0x55, unansweredTransportRx,
                                                         unansweredTransportTx);
        ThingSetClient absentClient(absentTransport, unansweredClientRx, unansweredClientTx);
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

#if HAS_REAL_CONTROLLER
/* Normal mode with no other node: a frame is retransmitted for ever */
static void leaveLoopback()
{
    zassert_ok(can_stop(canDevice));
    zassert_ok(can_set_mode(canDevice, CAN_MODE_FD));
    zassert_ok(can_start(canDevice));
}

static void returnToLoopback()
{
    /* stopping fails the frame that is stuck; those waiting behind it then fail at
     * once, which they are given the time to do before the controller is restarted */
    zassert_ok(can_stop(canDevice));
    k_sleep(K_MSEC(100));
    zassert_ok(can_set_mode(canDevice, CAN_MODE_LOOPBACK | CAN_MODE_FD));
    zassert_ok(can_start(canDevice));
}

/* Requests on a bus where nothing is acknowledged must fail rather than hang, and must
 * not cost anything for good: once the bus is back, an exchange works again. The
 * multi-frame requests time out waiting for flow control while their first frame is
 * still waiting to go out; there are more of them than there are send contexts. */
ZCLIENT_SERVER_TEST(test_requests_without_acknowledgement,
    leaveLoopback();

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

    returnToLoopback();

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
ZTEST(ZephyrClientServer, test_requests_without_acknowledgement)
{
    ztest_test_skip();
}
#endif

/* Address claim. The tests play another node with raw frames; its EUI has to differ
 * from ours, or its claims are taken for our own and ignored. */
static const uint8_t otherEui[8] = { 0xDE, 0xAD, 0xBE, 0xEF, 0x01, 0x02, 0x03, 0x04 };

static void sendRaw(const Can::CanID &id, const uint8_t *data, uint8_t length)
{
    can_frame frame = {};
    frame.id = id;
    frame.flags = CAN_FRAME_IDE | CAN_FRAME_FDF;
    frame.dlc = can_bytes_to_dlc(length);
    if (length > 0) {
        memcpy(frame.data, data, length);
    }
    zassert_ok(can_send(canDevice, &frame, K_MSEC(100), nullptr, nullptr));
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
ZTEST(ZephyrClientServer, test_address_is_defended)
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

ZTEST(ZephyrClientServer, test_address_claims_are_reported)
{
    claimsHeard = 0;
    claimHeardFrom = 0;
    auto heard = [](const uint8_t *eui, uint8_t address) {
        if (memcmp(eui, otherEui, sizeof(otherEui)) == 0) {
            claimHeardFrom = address;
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
}

/* An interface that wants an address which another node holds takes another. It is the
 * setup that binds it, while another node keeps claiming 0x30: see testSetup. */
K_THREAD_STACK_DEFINE(otherNodeStack, 2048);
static k_thread otherNodeThread;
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
        nullptr, nullptr, nullptr, 2, 0, K_NO_WAIT);

    {
        ThingSetZephyrCanInterface latecomer(canDevice);
        if (latecomer.bind(0x30)) {
            latecomerAddress = latecomer.getNodeAddress();
        }
    }
    otherNodeStop = true;
    k_thread_join(&otherNodeThread, K_FOREVER);
}

ZTEST(ZephyrClientServer, test_address_conflict)
{
    LOG_INF("latecomer bound to 0x%x", latecomerAddress);
    zassert_not_equal(Can::CanID::broadcastAddress, latecomerAddress, "did not bind at all");
    zassert_not_equal(0x30, latecomerAddress, "bound to an address that another node holds");
}

/* A subscription can be given up: its thread ends and what it used is free for the
 * next one. More rounds than there are subscriptions to be had at once. */
static k_sem lifecycleReport;

ZTEST(ZephyrClientServer, test_subscription_lifecycle)
{
    auto server = ThingSetServerBuilder::build(canServerTransport);
    k_sem_init(&lifecycleReport, 0, 1);

    for (int round = 0; round < CONFIG_THINGSET_PLUS_PLUS_CAN_MAX_SUBSCRIPTIONS + 2; round++) {
        bool subscribed;
        int arrived;
        {
            ThingSetZephyrCanSubscriptionTransport subscription(clientInterface);
            subscribed = subscription.subscribe([](auto &, auto &) { k_sem_give(&lifecycleReport); });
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

/* Transport lifecycle: repeatedly create a client to a node that never
 * answers, let the request time out, and destroy the transport. Historically
 * in-flight context handling could leak send contexts from a 4-deep slab and
 * left timers/work items pointing at destroyed (stack-allocated) transports.
 * Six cycles (> slab depth) surface a reintroduced leak as ISOTP_NO_CTX_LEFT,
 * and the final exchange proves the shared client still works. */
ZCLIENT_SERVER_TEST(test_client_lifecycle_absent_node,
    for (int i = 0; i < 6; i++) {
        std::array<uint8_t, 64> transportRx;
        std::array<uint8_t, 64> transportTx;
        std::array<uint8_t, 64> absentClientRx;
        std::array<uint8_t, 64> absentClientTx;
        ThingSetZephyrCanClientTransport absentTransport(clientInterface, 0x55, transportRx,
                                                         transportTx);
        ThingSetClient absentClient(absentTransport, absentClientRx, absentClientTx);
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
    std::array<uint8_t, 64> transportRx;
    std::array<uint8_t, 64> transportTx;
    std::array<uint8_t, 64> silentClientRx;
    std::array<uint8_t, 64> silentClientTx;
    ThingSetZephyrCanClientTransport silentTransport(clientInterface, 0x55, transportRx,
                                                     transportTx);
    ThingSetClient silentClient(silentTransport, silentClientRx, silentClientTx);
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
ZTEST(ZephyrClientServer, test_connect_fails_when_filters_exhausted)
{
    struct can_filter filter = {
        .id = 0x100,
        .mask = CAN_EXT_ID_MASK,
        .flags = CAN_FILTER_IDE,
    };
    int filterIds[128];
    int count = 0;

    while (count < (int)ARRAY_SIZE(filterIds)) {
        int id = can_add_rx_filter(
            canDevice, [](const struct device *, struct can_frame *, void *) {}, nullptr, &filter);
        if (id < 0) {
            break;
        }
        filterIds[count++] = id;
    }
    zassert_true(count < (int)ARRAY_SIZE(filterIds), "expected to exhaust CAN RX filters");

    std::array<uint8_t, 64> rxBuffer;
    std::array<uint8_t, 64> txBuffer;
    ThingSetZephyrCanClientTransport transport(clientInterface, 0x01, rxBuffer, txBuffer);
    zassert_false(transport.connect(), "connect() must fail with no free RX filters");

    for (int i = 0; i < count; i++) {
        can_remove_rx_filter(canDevice, filterIds[i]);
    }

    zassert_true(transport.connect(), "connect() must succeed again once filters are free");
}

static void *testSetup(void)
{
    // Not allowed until interface is bound to address
    zassert_false(clientInterface.claimAddress());

    zassert_equal(0, can_set_mode(canDevice, CAN_MODE_LOOPBACK | CAN_MODE_FD));
    zassert_equal(0, can_start(canDevice));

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

    return nullptr;
}

ZTEST_SUITE(ZephyrClientServer, NULL, testSetup, NULL, NULL, NULL);

/* Publishing on a bus where nothing is acknowledged must fail, after the time allowed
 * for a report frame, rather than block. More reports than can wait at once. */
ZTEST(ZephyrReports, test_report_fails_without_acknowledgement)
{
#if HAS_REAL_CONTROLLER
    auto server = ThingSetServerBuilder::build(canServerTransport);
    leaveLoopback();

    for (int round = 0; round < 8; round++) {
        int64_t start = k_uptime_get();
        bool published = server.publish(totalVoltage);
        int elapsed = (int)(k_uptime_get() - start);
        LOG_INF("round %d: publish returned %d after %d ms", round, published, elapsed);
        zassert_false(published, "round %d: publish must not succeed on a dead bus", round);
        zassert_true(elapsed <= CONFIG_THINGSET_PLUS_PLUS_CAN_REPORT_SEND_TIMEOUT + 20,
                     "round %d: publish took %d ms", round, elapsed);
    }

    returnToLoopback();

    k_sem_reset(&report.arrived);
    totalVoltage = 61.5f;
    zassert_true(server.publish(totalVoltage), "publish must work again once the bus is back");
    zassert_ok(k_sem_take(&report.arrived, K_SECONDS(1)));
    zassert_equal(61.5f, report.voltage);
    totalVoltage = 24.0f;
#else
    ztest_test_skip();
#endif
}

/* Each subscription holds a hardware RX filter for good, and a controller may have as
 * few as eight (STM32H7 FDCAN, extended IDs), which the interfaces, the server and the
 * client tests above already need. Hence a suite of their own: suites run in
 * alphabetical order, so this one subscribes after the client transports have gone. */
static void *reportsSetup(void)
{
    k_sem_init(&report.arrived, 0, 1);
    k_sem_init(&control.arrived, 0, 1);
    zassert_true(reportSubscription.subscribe([](auto &sender, auto &decoder) { receive(report, sender, decoder); }));
    zassert_true(controlSubscription.subscribe([](auto &sender, auto &decoder) { receive(control, sender, decoder); }));
    return nullptr;
}

ZTEST_SUITE(ZephyrReports, NULL, reportsSetup, NULL, NULL, NULL);