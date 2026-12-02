/*
 * Copyright (c) 2026 Brill Power.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/* Zephyr's network headers are not written to the warning set of the tests */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wtype-limits"
#pragma GCC diagnostic ignored "-Wshadow"
#include "test_network.h"
#include <zephyr/device.h>
#include <zephyr/net/dummy.h>
#include <zephyr/net/net_ip.h>
#include <zephyr/net/net_pkt.h>
#pragma GCC diagnostic pop

K_MSGQ_DEFINE(test_network_datagrams, sizeof(struct test_network_datagram), 8, 4);

static void test_network_init(struct net_if *iface)
{
    /* 00-00-5E-00-53-xx is set aside for documentation (RFC 7042) */
    static uint8_t link_address[] = { 0x00, 0x00, 0x5E, 0x00, 0x53, 0x01 };
    struct in_addr address;
    struct in_addr netmask;

    net_if_set_link_addr(iface, link_address, sizeof(link_address), NET_LINK_DUMMY);

    net_addr_pton(AF_INET, TEST_NETWORK_ADDRESS, &address);
    net_addr_pton(AF_INET, "255.255.255.0", &netmask);
    net_if_ipv4_addr_add(iface, &address, NET_ADDR_MANUAL, 0);
    net_if_ipv4_set_netmask_by_addr(iface, &address, &netmask);
}

/* Called by the network stack with what would go out on the wire */
static int test_network_send(const struct device *dev, struct net_pkt *pkt)
{
    /* static: too big for the stack of the thread that sends, which calls this */
    static struct test_network_datagram datagram;
    struct net_ipv4_hdr ip;
    struct net_udp_hdr udp;

    ARG_UNUSED(dev);

    net_pkt_cursor_init(pkt);
    if (net_pkt_read(pkt, &ip, sizeof(ip)) != 0 || (ip.vhl & 0xF0) != 0x40 || ip.proto != IPPROTO_UDP) {
        return 0;
    }
    /* options, of which there are none as a rule */
    if (net_pkt_skip(pkt, (ip.vhl & 0x0F) * 4U - sizeof(ip)) != 0 || net_pkt_read(pkt, &udp, sizeof(udp)) != 0) {
        return 0;
    }

    memcpy(&datagram.destination, ip.dst, sizeof(datagram.destination));
    datagram.port = ntohs(udp.dst_port);
    datagram.length = ntohs(udp.len) - sizeof(udp);
    memset(datagram.payload, 0, sizeof(datagram.payload));
    if (net_pkt_read(pkt, datagram.payload, MIN(datagram.length, sizeof(datagram.payload))) != 0) {
        return 0;
    }
    (void)k_msgq_put(&test_network_datagrams, &datagram, K_NO_WAIT);

    return 0;
}

static const struct dummy_api test_network_api = {
    .iface_api.init = test_network_init,
    .send = test_network_send,
};

NET_DEVICE_INIT(test_network, "test_network", NULL, NULL, NULL, NULL, CONFIG_KERNEL_INIT_PRIORITY_DEFAULT,
                &test_network_api, DUMMY_L2, NET_L2_GET_CTX_TYPE(DUMMY_L2), 1500);

struct net_if *test_network_interface(void)
{
    return net_if_lookup_by_dev(DEVICE_GET(test_network));
}
