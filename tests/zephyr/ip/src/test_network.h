/*
 * Copyright (c) 2026 Brill Power.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef THINGSET_TEST_NETWORK_H_
#define THINGSET_TEST_NETWORK_H_

/**
 * @file
 * A network interface for the tests, with an address of its own (192.0.2.1/24) and
 * nothing at the other end.
 *
 * What is sent to the interface's own address never leaves the network stack, which
 * hands it straight back: that is how the clients of the tests reach the server. What
 * is broadcast does leave, and nothing brings it back: a node does not hear its own
 * broadcasts. The interface keeps the UDP datagrams that are sent through it, for the
 * tests to look at.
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
    /** Where it was sent to, in network byte order */
    uint32_t destination;
    /** The port it was sent to, in host byte order */
    uint16_t port;
    /** The length of the payload, of which no more than is kept below */
    uint16_t length;
    uint8_t payload[600];
};

/** The interface */
struct net_if *test_network_interface(void);

/** The datagrams that have been sent and not yet looked at: a queue of struct
 * test_network_datagram */
extern struct k_msgq test_network_datagrams;

#ifdef __cplusplus
}
#endif

#endif /* THINGSET_TEST_NETWORK_H_ */
