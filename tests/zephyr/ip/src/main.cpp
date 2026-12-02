/*
 * Copyright (c) 2026 Brill Power.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * ThingSet over IP: a server on a network interface of the tests' own (see
 * test_network.h), and clients that reach it at the address of the interface. Requests
 * and responses go over TCP. Reports are broadcast over UDP: what the server sends is
 * looked at, as a node does not hear its own broadcasts.
 */
#include <zephyr/ztest.h>
#ifdef CONFIG_USERSPACE
#include <zephyr/app_memory/app_memdomain.h>
#endif

#include "test_network.h"
#include <array>
#include <atomic>
#include <thingset++/ThingSetClient.hpp>
#include <thingset++/ThingSetFunction.hpp>
#include <thingset++/ThingSetServer.hpp>
#include <thingset++/ip/StreamingUdp.hpp>
#include <thingset++/ip/sockets/ThingSetSocketClientTransport.hpp>
#include <thingset++/ip/sockets/ThingSetSocketServerTransport.hpp>
#include <thingset++/ip/sockets/ZephyrStubs.h>
#include <thingset++/ip/sockets/thingset_ip_access.hpp>
#include <zephyr/net/socket.h>
#include <zephyr/sys/byteorder.h>

LOG_MODULE_REGISTER(thingsetplusplustest, CONFIG_THINGSET_PLUS_PLUS_LOG_LEVEL);

using namespace ThingSet;
using namespace ThingSet::Ip::Sockets;

#define SERVER_ADDRESS TEST_NETWORK_ADDRESS
#define REPORT_PORT    9002

ThingSetReadWriteProperty<float> totalVoltage{ 0x300, 0, "totalVoltage", 24.0f };

ThingSetUserFunction<0x1000, 0x0, "xAddNumber", int, int, int> doSomething([](auto x, auto y) { return x + y; });

/* Reports the mode of the thread that handles the request */
ThingSetUserFunction<0x1100, 0x0, "xIsUserContext", int> isUserContext([]() { return k_is_user_context() ? 1 : 0; });

/*
 * With CONFIG_USERSPACE (see userspace.conf) the tests and the threads of the server
 * run in user mode. That asks of this file what it asks of an application:
 *
 * - Its globals and those of ThingSet++ are in a partition that the threads can reach
 *   (see CMakeLists.txt), and its kernel objects are not.
 * - The server transport is made in supervisor mode, and a thread is given the use of
 *   it in supervisor mode: thingset_ip_grant_access().
 * - The server is told to listen by a user thread, so that the threads it starts are
 *   user threads.
 */
#define EXPECT_USER_MODE IS_ENABLED(CONFIG_USERSPACE)

#ifdef CONFIG_USERSPACE
K_APPMEM_PARTITION_DEFINE(thingset_partition);
#endif

/* A request or a response that carries it is of several hundred bytes */
using LargeArray = std::array<float, 150>;
ThingSetReadWriteProperty<LargeArray> largeArray{ 0x400, 0, "largeArray" };

/* The server, as an application has it: one, for good. It is made by the setup of the
 * suite, by when the interface has its address. */
static ThingSetSocketServerTransport &serverTransport()
{
    static ThingSetSocketServerTransport transport(test_network_interface());
    return transport;
}

using Server = decltype(ThingSetServerBuilder::build(serverTransport()));

static Server &server()
{
    static Server instance = ThingSetServerBuilder::build(serverTransport());
    return instance;
}

static std::array<uint8_t, 1024> clientRxBuffer;
static std::array<uint8_t, 1024> clientTxBuffer;

ZTEST_USER(ZephyrIp, test_get_float)
{
    ThingSetSocketClientTransport transport(SERVER_ADDRESS);
    ThingSetClient client(transport, clientRxBuffer, clientTxBuffer);
    zassert_true(client.connect());

    float value;
    auto result = client.get(0x300, value);
    zassert_true(result.success());
    zassert_equal(ThingSetStatusCode::content, result.code());
    zassert_equal(24.0f, value);
}

ZTEST_USER(ZephyrIp, test_exec_function)
{
    ThingSetSocketClientTransport transport(SERVER_ADDRESS);
    ThingSetClient client(transport, clientRxBuffer, clientTxBuffer);
    zassert_true(client.connect());

    int value;
    auto result = client.exec(0x1000, &value, 2, 3);
    zassert_true(result.success());
    zassert_equal(ThingSetStatusCode::changed, result.code());
    zassert_equal(5, value);
}

ZTEST_USER(ZephyrIp, test_update)
{
    ThingSetSocketClientTransport transport(SERVER_ADDRESS);
    ThingSetClient client(transport, clientRxBuffer, clientTxBuffer);
    zassert_true(client.connect());

    auto result = client.update("totalVoltage", 25.0f);
    zassert_true(result.success());
    zassert_equal(ThingSetStatusCode::changed, result.code());
    zassert_equal(25.0f, totalVoltage.getValue());
    totalVoltage = 24.0f;
}

/* A response of several hundred bytes */
ZTEST_USER(ZephyrIp, test_get_large_response)
{
    ThingSetSocketClientTransport transport(SERVER_ADDRESS);
    ThingSetClient client(transport, clientRxBuffer, clientTxBuffer);
    zassert_true(client.connect());

    for (int round = 0; round < 5; round++) {
        for (size_t i = 0; i < largeArray.size(); i++) {
            largeArray[i] = 0.5f * i + round;
        }
        LargeArray values{};
        auto result = client.get(0x400, values);
        zassert_true(result.success(), "round %d", round);
        zassert_equal(ThingSetStatusCode::content, result.code());
        for (size_t i = 0; i < values.size(); i++) {
            zassert_equal(0.5f * i + round, values[i], "round %d: element %d differs", round, (int)i);
        }
    }
}

/* A request of several hundred bytes */
ZTEST_USER(ZephyrIp, test_update_large_request)
{
    ThingSetSocketClientTransport transport(SERVER_ADDRESS);
    ThingSetClient client(transport, clientRxBuffer, clientTxBuffer);
    zassert_true(client.connect());

    for (int round = 0; round < 5; round++) {
        LargeArray values;
        for (size_t i = 0; i < values.size(); i++) {
            values[i] = 0.25f * i - round;
        }
        auto result = client.update("largeArray", values);
        zassert_true(result.success(), "round %d", round);
        zassert_equal(ThingSetStatusCode::changed, result.code());
        for (size_t i = 0; i < values.size(); i++) {
            zassert_equal(values[i], largeArray[i], "round %d: element %d differs", round, (int)i);
        }
    }
}

/*
 * TCP delivers bytes, not requests: a request may come in as many pieces as the network
 * and the client please. The tests below send requests piece by piece, over a socket
 * of their own.
 */

/* A connection to the server over which the test sends what it likes */
class RawClient
{
private:
    int _socket;

public:
    RawClient() : _socket(zsock_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP))
    {}

    ~RawClient()
    {
        zsock_close(_socket);
    }

    bool connect()
    {
        sockaddr_in address = {};
        address.sin_family = AF_INET;
        address.sin_port = htons(9001);
        zsock_inet_pton(AF_INET, SERVER_ADDRESS, &address.sin_addr);
        return _socket >= 0 && zsock_connect(_socket, (sockaddr *)&address, sizeof(address)) == 0;
    }

    bool send(const uint8_t *data, size_t length)
    {
        return zsock_send(_socket, data, length, 0) == (ssize_t)length;
    }

    /* The number of bytes received, 0 if the server closed the connection, -EAGAIN if
     * nothing came in time. It does not wait in the kernel, which would take memory
     * from the resource pool of the thread. */
    int receive(uint8_t *buffer, size_t size, int timeoutMs)
    {
        for (int waited = 0;; waited += 10) {
            int received = zsock_recv(_socket, buffer, size, ZSOCK_MSG_DONTWAIT);
            if (received >= 0) {
                return received;
            }
            if (errno != EAGAIN) {
                return -errno;
            }
            if (waited >= timeoutMs) {
                return -EAGAIN;
            }
            k_sleep(K_MSEC(10));
        }
    }
};

/* More than the test waits for a response: the time the server gives a request to
 * arrive in full is well within it */
#define RESPONSE_TIMEOUT_MS (CONFIG_THINGSET_PLUS_PLUS_SOCKET_SERVER_REQUEST_TIMEOUT + 1000)

/* An update of the large array, as a client encodes it. Returns its length. */
template <size_t Elements>
static size_t encodeLargeUpdate(uint8_t *request, size_t size, const std::array<float, Elements> &values)
{
    request[0] = (uint8_t)ThingSetBinaryRequestType::update;
    FixedDepthThingSetBinaryEncoder encoder(request + 1, size - 1);
    zassert_true(encoder.encode("") && encoder.encodeMapStart() && encoder.encode("largeArray")
                 && encoder.encode(values) && encoder.encodeMapEnd());
    return 1 + encoder.getEncodedLength();
}

static uint8_t rawRequest[2048];

/* That the server is still there for the next client */
static void expectServerAnswers()
{
    ThingSetSocketClientTransport transport(SERVER_ADDRESS);
    ThingSetClient client(transport, clientRxBuffer, clientTxBuffer);
    zassert_true(client.connect());
    float value;
    zassert_true(client.get(0x300, value).success());
    zassert_equal(24.0f, value);
}

/* A request that arrives in two or three pieces, some time apart, is handled once, when
 * all of it is there */
ZTEST_USER(ZephyrIp, test_request_in_pieces)
{
    RawClient client;
    zassert_true(client.connect());

    int round = 0;
    LargeArray values;
    size_t length = encodeLargeUpdate(rawRequest, sizeof(rawRequest), values);
    const size_t cuts[][2] = {
        { 1, length },          /* the type alone */
        { 2, length },          /* the endpoint, and none of what to update */
        { 300, length },        /* in the middle of the array */
        { length - 1, length }, /* all but the last byte */
        { 100, 500 },           /* three pieces */
    };
    for (auto &cut : cuts) {
        round++;
        for (size_t i = 0; i < values.size(); i++) {
            values[i] = 0.5f * i + round;
        }
        zassert_equal(length, encodeLargeUpdate(rawRequest, sizeof(rawRequest), values));

        zassert_true(client.send(rawRequest, cut[0]));
        k_sleep(K_MSEC(50));
        zassert_true(client.send(rawRequest + cut[0], cut[1] - cut[0]));
        if (cut[1] < length) {
            k_sleep(K_MSEC(50));
            zassert_true(client.send(rawRequest + cut[1], length - cut[1]));
        }

        uint8_t response[16];
        int received = client.receive(response, sizeof(response), RESPONSE_TIMEOUT_MS);
        zassert_true(received >= 1, "round %d: %d", round, received);
        zassert_equal(ThingSetStatusCode::changed, response[0], "round %d: status 0x%x", round, response[0]);
        for (size_t i = 0; i < values.size(); i++) {
            zassert_equal(values[i], largeArray[i], "round %d: element %d differs", round, (int)i);
        }
        /* one response to one request */
        zassert_equal(-EAGAIN, client.receive(response, sizeof(response), 100), "round %d", round);
    }
}

/* A request that is not a binary one is handed on as it comes, without a wait for more
 * of it: nothing says where it would end */
ZTEST_USER(ZephyrIp, test_request_that_is_not_binary_is_not_waited_for)
{
    RawClient client;
    zassert_true(client.connect());

    const char request[] = "?totalVoltage";
    zassert_true(client.send((const uint8_t *)request, strlen(request)));
    uint8_t response[64];
    zassert_true(client.receive(response, sizeof(response), CONFIG_THINGSET_PLUS_PLUS_SOCKET_SERVER_REQUEST_TIMEOUT / 2)
                 >= 1);
}

/* Of a request that never arrives in full nothing is handled. The client is told so and
 * the connection is closed, as there is no telling where its next request would start. */
ZTEST_USER(ZephyrIp, test_request_never_finished)
{
    LargeArray before;
    for (size_t i = 0; i < before.size(); i++) {
        before[i] = -1.0f * i;
    }
    largeArray = before;

    LargeArray values = {};
    size_t length = encodeLargeUpdate(rawRequest, sizeof(rawRequest), values);
    {
        RawClient client;
        zassert_true(client.connect());
        zassert_true(client.send(rawRequest, length / 2));

        uint8_t response[16];
        int received = client.receive(response, sizeof(response), RESPONSE_TIMEOUT_MS);
        zassert_equal(1, received, "%d", received);
        zassert_equal(ThingSetStatusCode::requestIncomplete, response[0], "status 0x%x", response[0]);
        zassert_equal(0, client.receive(response, sizeof(response), RESPONSE_TIMEOUT_MS), "connection still open");
    }
    for (size_t i = 0; i < before.size(); i++) {
        zassert_equal(before[i], largeArray[i], "element %d was changed", (int)i);
    }
    expectServerAnswers();
}

/* Nor is anything handled of a request that is longer than the server has room for */
ZTEST_USER(ZephyrIp, test_request_longer_than_the_receive_buffer)
{
    LargeArray before;
    for (size_t i = 0; i < before.size(); i++) {
        before[i] = 2.0f * i;
    }
    largeArray = before;

    static std::array<float, 300> tooMany;
    size_t length = encodeLargeUpdate(rawRequest, sizeof(rawRequest), tooMany);
    zassert_true(length > CONFIG_THINGSET_PLUS_PLUS_SOCKET_SERVER_RX_BUFFER_SIZE);
    {
        RawClient client;
        zassert_true(client.connect());
        zassert_true(client.send(rawRequest, length));

        uint8_t response[16];
        int received = client.receive(response, sizeof(response), RESPONSE_TIMEOUT_MS);
        zassert_equal(1, received, "%d", received);
        zassert_equal(ThingSetStatusCode::requestTooLarge, response[0], "status 0x%x", response[0]);
        zassert_equal(0, client.receive(response, sizeof(response), RESPONSE_TIMEOUT_MS), "connection still open");
    }
    for (size_t i = 0; i < before.size(); i++) {
        zassert_equal(before[i], largeArray[i], "element %d was changed", (int)i);
    }
    expectServerAnswers();
}

/* A client that has gone leaves its place to the next: more clients, one after
 * another, than the server takes at once. */
ZTEST_USER(ZephyrIp, test_clients_one_after_another)
{
    for (int i = 0; i < THINGSET_SERVER_MAX_CLIENTS + 4; i++) {
        ThingSetSocketClientTransport transport(SERVER_ADDRESS);
        ThingSetClient client(transport, clientRxBuffer, clientTxBuffer);
        zassert_true(client.connect(), "client %d could not connect", i);

        int value;
        auto result = client.exec(0x1000, &value, i, 1);
        zassert_true(result.success(), "client %d", i);
        zassert_equal(i + 1, value);
    }
}

/* Several clients at once, each served in its turn */
ZTEST_USER(ZephyrIp, test_clients_at_once)
{
    static std::array<std::array<uint8_t, 64>, 4> rxBuffers;
    static std::array<std::array<uint8_t, 64>, 4> txBuffers;
    ThingSetSocketClientTransport transports[4] = {
        ThingSetSocketClientTransport(SERVER_ADDRESS),
        ThingSetSocketClientTransport(SERVER_ADDRESS),
        ThingSetSocketClientTransport(SERVER_ADDRESS),
        ThingSetSocketClientTransport(SERVER_ADDRESS),
    };
    for (auto &transport : transports) {
        zassert_true(transport.connect());
    }
    for (int round = 0; round < 3; round++) {
        for (size_t i = 0; i < ARRAY_SIZE(transports); i++) {
            ThingSetClient client(transports[i], rxBuffers[i], txBuffers[i]);
            int value;
            auto result = client.exec(0x1000, &value, (int)i, round);
            zassert_true(result.success(), "round %d, client %d", round, (int)i);
            zassert_equal((int)i + round, value);
        }
    }
}

/* Waits for the next datagram that the server broadcasts */
static bool nextReport(test_network_datagram &datagram)
{
    in_addr broadcast;
    zsock_inet_pton(AF_INET, TEST_NETWORK_BROADCAST, &broadcast);

    while (k_msgq_get(&test_network_datagrams, &datagram, K_MSEC(500)) == 0) {
        if (datagram.destination == broadcast.s_addr && datagram.port == REPORT_PORT) {
            return true;
        }
    }
    return false;
}

/* Reports are broadcast over UDP to port 9002 of the subnet, each with the next message
 * number */
ZTEST_USER(ZephyrIp, test_reports_are_broadcast)
{
    k_msgq_purge(&test_network_datagrams);
    uint8_t firstNumber = 0;

    for (int i = 0; i < 3; i++) {
        totalVoltage = 30.0f + i;
        zassert_true(server().publish(totalVoltage), "report %d not published", i);

        static test_network_datagram report;
        zassert_true(nextReport(report), "report %d not sent", i);
        zassert_true(report.length > 2, "report %d is of %d bytes", i, report.length);
        /* a small report fits in a single frame */
        zassert_equal(Ip::MessageType::single,
                      (Ip::MessageType)(report.payload[0] & THINGSET_STREAMING_MESSAGE_TYPE_MASK));
        if (i == 0) {
            firstNumber = report.payload[1];
        }
        zassert_equal((uint8_t)(firstNumber + i), report.payload[1], "message number of report %d", i);

        /* it ends with the value, as a float */
        float value = 30.0f + i;
        uint32_t bits;
        memcpy(&bits, &value, sizeof(bits));
        zassert_equal(0xFA, report.payload[report.length - 5]);
        zassert_equal(bits, sys_get_be32(&report.payload[report.length - 4]));
    }
    totalVoltage = 24.0f;
}

/* A report that does not fit in a frame is sent in several: a first, then
 * consecutive ones, then a last, all with the same message number */
ZTEST_USER(ZephyrIp, test_large_report_is_broadcast_in_frames)
{
    k_msgq_purge(&test_network_datagrams);
    for (size_t i = 0; i < largeArray.size(); i++) {
        largeArray[i] = 0.125f * i;
    }
    zassert_true(server().publish(largeArray));

    static test_network_datagram frame;
    zassert_true(nextReport(frame), "nothing sent");
    zassert_equal(Ip::MessageType::first, (Ip::MessageType)(frame.payload[0] & THINGSET_STREAMING_MESSAGE_TYPE_MASK));
    uint8_t number = frame.payload[1];
    size_t bytes = frame.length;
    int frames = 1;
    Ip::MessageType type;
    do {
        zassert_true(nextReport(frame), "frame %d not sent", frames);
        zassert_equal(number, frame.payload[1], "message number of frame %d", frames);
        type = (Ip::MessageType)(frame.payload[0] & THINGSET_STREAMING_MESSAGE_TYPE_MASK);
        bytes += frame.length;
        frames++;
    } while (type == Ip::MessageType::consecutive);
    zassert_equal(Ip::MessageType::last, type);
    LOG_INF("report of %d bytes sent in %d frames", (int)bytes, frames);
    zassert_true(bytes > 5 * largeArray.size(), "only %d bytes sent", (int)bytes);
}

/* The client makes its requests, and the server handles them, in user mode if there is
 * one: the server's part is done by its handler thread. */
ZTEST_USER(ZephyrIp, test_mode_of_client_and_server)
{
    zassert_equal(EXPECT_USER_MODE, k_is_user_context(), "client thread");

    ThingSetSocketClientTransport transport(SERVER_ADDRESS);
    ThingSetClient client(transport, clientRxBuffer, clientTxBuffer);
    zassert_true(client.connect());

    int handledInUserMode;
    auto result = client.exec(0x1100, &handledInUserMode);
    zassert_true(result.success());
    zassert_equal(EXPECT_USER_MODE, handledInUserMode, "thread that handled the request");
}

/* A user thread cannot start a thread of a higher priority than its own: the kernel
 * ends it for trying. The server is to refuse to listen instead, and to be none the
 * worse for it: the setup of the suite has it listen after it has refused. */
static bool listenedBelowPriority;

ZTEST_USER(ZephyrIp, test_listen_refused_to_thread_of_lower_priority)
{
    if (EXPECT_USER_MODE) {
        zassert_false(listenedBelowPriority, "a user thread started threads of a higher priority than its own");
    }
    else {
        ztest_test_skip();
    }
}

/* A thread that the kernel has yet to set up cannot be given anything that lasts */
static __noinit k_thread threadNotCreated;

ZTEST(ZephyrIp, test_access_refused_for_thread_that_does_not_exist)
{
    zassert_equal(EXPECT_USER_MODE ? -ESRCH : 0, thingset_ip_grant_access(serverTransport(), &threadNotCreated));
}

/* Gives a thread the use of the server, and of what the tests look at. Runs in
 * supervisor mode. */
static void grantAccess(k_tid_t thread)
{
    zassert_ok(thingset_ip_grant_access(serverTransport(), thread));
    k_object_access_grant(&test_network_datagrams, thread);
}

/* Before each test, in the thread of the test, which is yet to leave supervisor mode */
static void grantAccessToTest(void *)
{
    grantAccess(k_current_get());
}

/* As an application does it: create the thread, give it access, start it */
static __noinit k_thread setupThread;
K_THREAD_STACK_DEFINE(setupStack, 4096);

static void runUnprivileged(void (*function)(), int priority)
{
    k_thread_create(
        &setupThread, setupStack, K_THREAD_STACK_SIZEOF(setupStack),
        [](void *entry, void *, void *) { ((void (*)())entry)(); }, (void *)function, nullptr, nullptr, priority,
        K_USER, K_FOREVER);
    grantAccess(&setupThread);
    k_thread_start(&setupThread);
    k_thread_join(&setupThread, K_FOREVER);
}

#ifdef CONFIG_THINGSET_PLUS_PLUS_TEST_LOAD
/*
 * What matters more than communication in an application: a thread of the highest
 * priority, in supervisor mode, that takes the processor for 3 ms in every 10 ms and
 * does not let go of it meanwhile. It runs from the setup for as long as there are
 * tests. See load.conf.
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

/* Sanity check of the conditions rather than of the server: without it, a
 * configuration in which the load does not run would pass every other test. */
ZTEST_USER(ZephyrIp, test_load_takes_the_processor)
{
    BUILD_ASSERT(CONFIG_THINGSET_PLUS_PLUS_SOCKET_ACCEPT_THREAD_PRIORITY > 0
                     && CONFIG_THINGSET_PLUS_PLUS_SOCKET_HANDLER_THREAD_PRIORITY > 0,
                 "the threads of the server are to be below the load");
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
/* There is a cooperative priority to be had (see load.conf), and no thread is to have
 * it: not of the tests, of the server, of the network stack or of the kernel. */
ZTEST(ZephyrIp, test_no_thread_is_cooperative)
{
    static int threads;
    static int cooperative;
    threads = 0;
    cooperative = 0;
    k_thread_foreach(
        [](const struct k_thread *thread, void *) {
            threads++;
            printk("priority %3d: %s%s\n", thread->base.prio, k_thread_name_get((k_tid_t)thread),
                   thread->base.prio < 0 ? " (cooperative)" : "");
            if (thread->base.prio < 0) {
                cooperative++;
            }
        },
        nullptr);
    printk("%d threads, %d of them cooperative\n", threads, cooperative);
    zassert_true(threads > 5);
    zassert_equal(0, cooperative);
}
#endif // CONFIG_THINGSET_PLUS_PLUS_TEST_LOAD

static bool listening;

static void *testSetup(void)
{
#ifdef CONFIG_THINGSET_PLUS_PLUS_TEST_LOAD
    startLoad();
#endif
#ifdef CONFIG_USERSPACE
    zassert_ok(k_mem_domain_add_partition(&k_mem_domain_default, &thingset_partition));
#endif
    /* the transport and the server are made here, in supervisor mode */
    (void)server();

    if (EXPECT_USER_MODE) {
        /* below the threads of the server */
        runUnprivileged([] { listenedBelowPriority = server().listen(); }, K_LOWEST_APPLICATION_THREAD_PRIO);
    }
    runUnprivileged([] { listening = server().listen(); }, CONFIG_THINGSET_PLUS_PLUS_SOCKET_HANDLER_THREAD_PRIORITY);
    zassert_true(listening);
    /* the server is listening once its thread has run */
    k_sleep(K_MSEC(100));
    return nullptr;
}

ZTEST_SUITE(ZephyrIp, NULL, testSetup, grantAccessToTest, NULL, NULL);
