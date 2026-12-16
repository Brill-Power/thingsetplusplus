/*
 * Copyright (c) 2026 Brill Power
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#pragma once

/**
 * @file
 * ThingSet over IP from user-mode threads (CONFIG_USERSPACE).
 *
 * Besides thingset_ip_grant_access(), the application has to see to it that:
 * - the data of the thingset++ library is in a partition of the thread's memory domain;
 * - transports are constructed in supervisor mode: they ask the network stack for the
 *   address of the interface;
 * - the thread that calls listen or subscribe, which starts the transport's threads, is
 *   of the same or a higher priority than they are, and has been granted whatever the
 *   application's callbacks use: they inherit its access;
 * - transports, servers and their buffers do not live on a stack: a user thread cannot
 *   reach the stack of another;
 * - every thread that publishes reports has been granted access too: it uses a socket
 *   of the server.
 */

#include "thingset++/ip/sockets/ThingSetSocketServerTransport.hpp"
#include "thingset++/ip/sockets/ThingSetSocketSubscriptionTransport.hpp"
#include <zephyr/kernel.h>

/**
 * Grants a thread access to the threads of the IP transport and to the sockets of a
 * server, and assigns it a resource pool. A thread that already has a pool keeps it:
 * that pool then needs room for a poll entry (struct zsock_pollfd, 8 bytes) per client
 * of the server, plus two.
 *
 * Call it in supervisor mode, after the thread is created and before the thread first
 * uses the transport. A K_THREAD_DEFINE thread exists once main() runs. The grant ends
 * with the thread. Without CONFIG_USERSPACE this function does nothing.
 *
 * @retval 0 on success
 * @retval -ESRCH if the thread does not exist
 */
int thingset_ip_grant_access(ThingSet::Ip::Sockets::ThingSetSocketServerTransport &transport, k_tid_t thread);

/** As above, for a thread that subscribes to reports over IP. */
int thingset_ip_grant_access(ThingSet::Ip::Sockets::ThingSetSocketSubscriptionTransport &transport, k_tid_t thread);
