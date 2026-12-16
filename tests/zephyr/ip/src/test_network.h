/*
 * Copyright (c) 2026 Brill Power.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef THINGSET_TEST_NETWORK_H_
#define THINGSET_TEST_NETWORK_H_

/**
 * @file
 * A network interface for the tests (192.0.2.1/24) with nothing at the other end. The
 * network stack hands back what is sent to the interface's own address, which is how
 * clients reach the server. Broadcasts do not come back: the UDP datagrams sent are
 * kept for the tests to look at.
 */

#include <zephyr/kernel.h>

/* Zephyr's network headers are not written to the warning set of the tests */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wtype-limits"
#pragma GCC diagnostic ignored "-Wshadow"
#include <zephyr/net/net_if.h>
#pragma GCC diagnostic pop

#ifdef __cplusplus
extern "C" {
#endif

#define TEST_NETWORK_ADDRESS   "192.0.2.1"
#define TEST_NETWORK_BROADCAST "192.0.2.255"

/** A UDP datagram that was sent through the interface */
struct test_network_datagram
{
    /** Destination address, in network byte order */
    uint32_t destination;
    /** Destination port, in host byte order */
    uint16_t port;
    /** Length of the payload, which may be more than is kept */
    uint16_t length;
    uint8_t payload[600];
};

struct net_if *test_network_interface(void);

/** Queue of struct test_network_datagram: what was sent and not yet looked at */
extern struct k_msgq test_network_datagrams;

#ifdef __cplusplus
}
#endif

#endif /* THINGSET_TEST_NETWORK_H_ */
