/*
 * Copyright (c) 2026 Brill Power.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include <zephyr/ztest.h>
#include <zephyr/app_memory/app_memdomain.h>
#include <zephyr/logging/log.h>
#include <zephyr/ztest_error_hook.h>

#include "partition.hpp"
#include <thingset++/ThingSet.hpp>
#include <thingset++/ThingSetServer.hpp>
#include <array>

using namespace ThingSet;

LOG_MODULE_REGISTER(thingsetplusplustest, LOG_LEVEL_INF);

/* Holds the globals of ThingSet++ and of this file; see CMakeLists.txt */
K_APPMEM_PARTITION_DEFINE(thingset_partition);

ThingSetReadWriteProperty<float> totalVoltage { 0x300, 0, "totalVoltage", 24.0f };

ThingSetUserFunction<0x1000, 0x0, "xAddNumber", int, int, int> addNumber([](auto x, auto y) { return x + y; });

/* Application code that is reached through a request: reports the mode it was called in */
ThingSetUserFunction<0x1100, 0x0, "xIsUserContext", int> isUserContext([]() { return k_is_user_context() ? 1 : 0; });

/// @brief A server with no transport, whose request handler can be called directly.
class TransportlessServer : public _ThingSetServer
{
public:
    TransportlessServer() : _ThingSetServer(nullptr)
    {}

    bool listen() override
    {
        return true;
    }

    using _ThingSetServer::handleBinaryRequest;
};

template <size_t RequestSize, size_t ResponseSize>
static int handle(const std::array<uint8_t, RequestSize> &request, std::array<uint8_t, ResponseSize> &response)
{
    TransportlessServer server;
    std::array<uint8_t, RequestSize> mutableRequest = request;
    return server.handleBinaryRequest(mutableRequest.data(), mutableRequest.size(), response.data(), response.size());
}

ZTEST_USER(ZephyrUserspace, test_runs_unprivileged)
{
    zassert_true(k_is_user_context());
}

ZTEST_USER(ZephyrUserspace, test_get)
{
    zassert_true(k_is_user_context());
    /* get 0x300 */
    std::array<uint8_t, 4> request { 0x01, 0x19, 0x03, 0x00 };
    std::array<uint8_t, 64> response;
    int length = handle(request, response);
    /* content, null, float32 24.0 */
    const uint8_t expected[] = { 0x85, 0xF6, 0xFA, 0x41, 0xC0, 0x00, 0x00 };
    zassert_equal((int)sizeof(expected), length, "unexpected response length %d", length);
    zassert_mem_equal(expected, response.data(), sizeof(expected));
}

ZTEST_USER(ZephyrUserspace, test_update)
{
    zassert_true(k_is_user_context());
    /* update root { 0x300: float32 25.0 } */
    std::array<uint8_t, 11> request { 0x07, 0x00, 0xA1, 0x19, 0x03, 0x00, 0xFA, 0x41, 0xC8, 0x00, 0x00 };
    std::array<uint8_t, 64> response;
    int length = handle(request, response);
    zassert_true(length >= 1);
    zassert_equal(ThingSetStatusCode::changed, response[0], "status 0x%x", response[0]);
    zassert_equal(25.0f, totalVoltage.getValue());
}

ZTEST_USER(ZephyrUserspace, test_exec)
{
    zassert_true(k_is_user_context());
    /* exec 0x1000 [2, 3] */
    std::array<uint8_t, 7> request { 0x02, 0x19, 0x10, 0x00, 0x82, 0x02, 0x03 };
    std::array<uint8_t, 64> response;
    int length = handle(request, response);
    zassert_true(length >= 2);
    zassert_equal(ThingSetStatusCode::changed, response[0], "status 0x%x", response[0]);
    zassert_equal(5, response[length - 1], "result 0x%x", response[length - 1]);
}

/* Application callbacks run in the thread that handles the request, so they are
 * unprivileged when that thread is. */
ZTEST_USER(ZephyrUserspace, test_callback_runs_unprivileged)
{
    /* exec 0x1100 [] */
    std::array<uint8_t, 5> request { 0x02, 0x19, 0x11, 0x00, 0x80 };
    std::array<uint8_t, 64> response;
    int length = handle(request, response);
    zassert_true(length >= 2);
    zassert_equal(ThingSetStatusCode::changed, response[0], "status 0x%x", response[0]);
    zassert_equal(1, response[length - 1], "callback did not run in user mode");
}

ZTEST_USER(ZephyrUserspace, test_unknown_node)
{
    /* get 0x7777 */
    std::array<uint8_t, 4> request { 0x01, 0x19, 0x77, 0x77 };
    std::array<uint8_t, 64> response;
    int length = handle(request, response);
    zassert_true(length >= 1);
    zassert_equal(ThingSetStatusCode::notFound, response[0], "status 0x%x", response[0]);
}

ZTEST_USER(ZephyrUserspace, test_logging)
{
    zassert_true(k_is_user_context());
    LOG_INF("logged from user mode, voltage x10: %d", (int)(totalVoltage.getValue() * 10));
    LOG_WRN("transient string: %s", "copied by the logging system call");
}

/* Sanity check of the environment rather than of ThingSet++: without it, a
 * configuration in which nothing is protected would pass every test above. */
ZTEST_USER(ZephyrUserspace, test_kernel_memory_is_protected)
{
    zassert_true(k_is_user_context());
    ztest_set_fault_valid(true);
    /* a kernel object, which is in no partition */
    volatile uint32_t value = *(volatile uint32_t *)&k_mem_domain_default;
    (void)value;
    zassert_unreachable("read of kernel memory from user mode did not fault");
}

void addThingSetPartition()
{
    static bool added;

    if (!added) {
        int result = k_mem_domain_add_partition(&k_mem_domain_default, &thingset_partition);
        zassert_equal(0, result, "failed to add partition: %d", result);
        added = true;
    }
}

static void *testSetup(void)
{
    /* runs privileged: let the user-mode test thread reach the ThingSet++ globals */
    addThingSetPartition();
    return nullptr;
}

ZTEST_SUITE(ZephyrUserspace, NULL, testSetup, NULL, NULL, NULL);
