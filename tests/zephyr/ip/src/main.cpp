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

#include <thingset++/ip/sockets/ThingSetSocketClientTransport.hpp>
#include <thingset++/ip/sockets/ThingSetSocketServerTransport.hpp>
#include <thingset++/ip/StreamingUdp.hpp>
#include <thingset++/ip/sockets/ZephyrStubs.h>
#include <thingset++/ThingSetClient.hpp>
#include <thingset++/ThingSetFunction.hpp>
#include <thingset++/ThingSetServer.hpp>
#include <zephyr/net/socket.h>
#include <zephyr/sys/byteorder.h>
#include <array>
#include "test_network.h"

LOG_MODULE_REGISTER(thingsetplusplustest, CONFIG_THINGSET_PLUS_PLUS_LOG_LEVEL);

using namespace ThingSet;
using namespace ThingSet::Ip::Sockets;

#define SERVER_ADDRESS TEST_NETWORK_ADDRESS
#define REPORT_PORT    9002

ThingSetReadWriteProperty<float> totalVoltage { 0x300, 0, "totalVoltage", 24.0f };

ThingSetUserFunction<0x1000, 0x0, "xAddNumber", int, int, int> doSomething([](auto x, auto y) { return x + y; });

/* A request or a response that carries it is of several hundred bytes */
using LargeArray = std::array<float, 150>;
ThingSetReadWriteProperty<LargeArray> largeArray { 0x400, 0, "largeArray" };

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

ZTEST(ZephyrIp, test_get_float)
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

ZTEST(ZephyrIp, test_exec_function)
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

ZTEST(ZephyrIp, test_update)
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
ZTEST(ZephyrIp, test_get_large_response)
{
    ThingSetSocketClientTransport transport(SERVER_ADDRESS);
    ThingSetClient client(transport, clientRxBuffer, clientTxBuffer);
    zassert_true(client.connect());

    for (int round = 0; round < 5; round++) {
        for (size_t i = 0; i < largeArray.size(); i++) {
            largeArray[i] = 0.5f * i + round;
        }
        LargeArray values {};
        auto result = client.get(0x400, values);
        zassert_true(result.success(), "round %d", round);
        zassert_equal(ThingSetStatusCode::content, result.code());
        for (size_t i = 0; i < values.size(); i++) {
            zassert_equal(0.5f * i + round, values[i], "round %d: element %d differs", round, (int)i);
        }
    }
}

/* A request of several hundred bytes */
ZTEST(ZephyrIp, test_update_large_request)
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

/* A client that has gone leaves its place to the next: more clients, one after
 * another, than the server takes at once. */
ZTEST(ZephyrIp, test_clients_one_after_another)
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
ZTEST(ZephyrIp, test_clients_at_once)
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
ZTEST(ZephyrIp, test_reports_are_broadcast)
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
        zassert_equal(Ip::MessageType::single, (Ip::MessageType)(report.payload[0] & THINGSET_STREAMING_MESSAGE_TYPE_MASK));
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
ZTEST(ZephyrIp, test_large_report_is_broadcast_in_frames)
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

static void *testSetup(void)
{
    zassert_true(server().listen());
    /* the server is listening once its thread has run */
    k_sleep(K_MSEC(100));
    return nullptr;
}

ZTEST_SUITE(ZephyrIp, NULL, testSetup, NULL, NULL, NULL);
