/*
 * Copyright (c) 2026 Brill Power
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#pragma once

/**
 * @file
 * Use of ThingSet over IP by threads that run in user mode (CONFIG_USERSPACE).
 *
 * A user thread can only use a kernel object that it has been granted access to. The
 * IP transport has threads of its own, and its sockets are kernel objects too, which
 * belong to the thread that created them: for a transport that is a global of the
 * application, that is the thread that runs before main(). Its threads also need a
 * resource pool, from which the kernel serves them when they wait on several sockets
 * at once. thingset_ip_grant_access() gives a thread access to the threads and to the
 * sockets of a transport, and the pool.
 *
 * What else the thread needs is for the application to arrange:
 *
 * - The data of ThingSet++ (the thingset++ library) has to be in a partition of the
 *   thread's memory domain.
 * - A transport has to be made in supervisor mode: it asks the network stack for the
 *   address of its interface, which a user thread may not.
 * - A server starts its threads when it is told to listen, and a subscription when it
 *   is subscribed to. Started by a user thread, they are user threads in the same
 *   memory domain, with the same resource pool, and with the access that thread has at
 *   that moment: whatever the application's callbacks use has to have been granted to
 *   it by then.
 * - Zephyr does not let a user thread start a thread of a higher priority than its
 *   own, so the thread that makes these calls must be of the same or a higher priority
 *   than the threads of the transport
 *   (CONFIG_THINGSET_PLUS_PLUS_SOCKET_ACCEPT_THREAD_PRIORITY and
 *   CONFIG_THINGSET_PLUS_PLUS_SOCKET_HANDLER_THREAD_PRIORITY; a subscription's thread
 *   is of priority 2). If it is not, the calls fail.
 * - A user thread cannot reach the stack of another. A transport, a server, and the
 *   buffers they are given must therefore not be local variables of a thread: globals
 *   of the application will do, if they are in a partition of the memory domain.
 * - Every thread that publishes reports uses a socket of the server, and needs the
 *   access to it that thingset_ip_grant_access() gives.
 */

#include "thingset++/ip/sockets/ThingSetSocketServerTransport.hpp"
#include "thingset++/ip/sockets/ThingSetSocketSubscriptionTransport.hpp"
#include <zephyr/kernel.h>

/**
 * Gives a thread what it needs to use a server over IP from user mode: access to the
 * threads of the IP transport and to the sockets of the server, and a resource pool.
 *
 * It does nothing else: no thread is started, and no memory is made accessible.
 *
 * To be called in supervisor mode, for a thread that exists and has yet to make its
 * first call to the transport: typically one that was created not to start by itself
 * (a delay of K_FOREVER), and is started after this call. A thread defined with
 * K_THREAD_DEFINE does not exist until the kernel has run the initialisation functions
 * of the application, so main() is the earliest place for the call. What is given ends
 * with the thread: for a thread that is started anew, call it anew.
 *
 * The resource pool is small, and sized for the transports alone. A thread that has
 * been assigned a pool already keeps it, and the threads of the transport use that one:
 * it then needs room for a copy of what they wait on at all times, eight bytes for each
 * of the clients that a server takes at once and eight more for each of the two other
 * threads.
 *
 * Without CONFIG_USERSPACE it has no effect, and returns 0.
 *
 * @param transport The server transport that the thread is to use.
 * @param thread The thread.
 *
 * @retval 0 on success.
 * @retval -ESRCH if the thread does not exist: it has yet to be created, or has ended.
 *         Nothing has been done.
 */
int thingset_ip_grant_access(ThingSet::Ip::Sockets::ThingSetSocketServerTransport &transport, k_tid_t thread);

/**
 * As above, for a thread that is to subscribe to reports over IP.
 *
 * @param transport The subscription transport that the thread is to use.
 * @param thread The thread.
 */
int thingset_ip_grant_access(ThingSet::Ip::Sockets::ThingSetSocketSubscriptionTransport &transport, k_tid_t thread);
