/*
 * Copyright (c) 2026 Brill Power
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef THINGSET_CAN_ACCESS_H_
#define THINGSET_CAN_ACCESS_H_

/**
 * @file
 * Use of ThingSet over CAN by threads that run in user mode (CONFIG_USERSPACE).
 *
 * A user thread can only use a kernel object that it has been granted access to, and
 * the CAN transport has a number of its own: threads, queues, semaphores, mutexes.
 * Two of its threads also need a resource pool, from which the kernel serves them when
 * they wait on several queues at once. @ref thingset_can_grant_access gives a thread
 * access to the objects and to the CAN controller, and the pool.
 *
 * What else the thread needs is for the application to arrange:
 *
 * - The data of ThingSet++ (the thingset++ library) has to be in a partition of the
 *   thread's memory domain.
 * - The transport starts its own threads when it is first used, that is in the bind,
 *   listen, connect and subscribe calls. Started by a user thread, they are user
 *   threads in the same memory domain, with the same resource pool, and with the access
 *   that thread has at that moment: whatever the application's callbacks use has to
 *   have been granted to it by then.
 * - Zephyr does not let a user thread start a thread of a higher priority than its
 *   own, so the thread that makes these calls must be of the same or a higher priority
 *   than the threads of the transport
 *   (CONFIG_THINGSET_PLUS_PLUS_CAN_SENDER_THREAD_PRIORITY,
 *   CONFIG_THINGSET_PLUS_PLUS_CAN_RECEIVER_THREAD_PRIORITY,
 *   CONFIG_THINGSET_PLUS_PLUS_CAN_SUBSCRIPTION_THREAD_PRIORITY and
 *   CONFIG_ISOTP_FAST_THREAD_PRIORITY). If it is not, the calls fail.
 * - A user thread cannot reach the stack of another. Whatever a thread of the transport
 *   is handed must therefore not be a local variable of the thread that hands it over:
 *   interfaces, transports and servers, the buffers they are given, the buffers that
 *   requests are sent from, and the options given to isotp_fast_bind(). Globals of the
 *   application will do, if they are in a partition of the memory domain.
 * - Subscriptions keep a decoder for each node that they hear from, which comes from
 *   the C++ heap. With user mode the C library's heap can be much smaller than without
 *   (see CONFIG_COMMON_LIBC_MALLOC_ARENA_SIZE).
 */

#include <zephyr/device.h>
#include <zephyr/kernel.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Gives a thread what it needs to use ThingSet over a CAN controller from user mode:
 * access to the kernel objects of the CAN transport and to the controller, and a
 * resource pool.
 *
 * It does nothing else: no thread is started, and no memory is made accessible.
 *
 * To be called in supervisor mode, for a thread that exists and has yet to make its
 * first call to the transport: typically one that was created not to start by itself
 * (a delay of K_FOREVER), and is started after this call. A thread defined with
 * K_THREAD_DEFINE does not exist until the kernel has run the initialisation functions
 * of the application, so main() is the earliest place for the call. What is given ends
 * with the thread: for a thread that is started anew, call it anew. Call it once for
 * each controller that the thread uses.
 *
 * The resource pool is small, and sized for the transport alone. A thread that has
 * been assigned a pool already keeps it, and the threads of the transport use that one:
 * it then needs room for a copy of CONFIG_THINGSET_PLUS_PLUS_CAN_RECEIVER_MAX_FILTERS
 * and one of CONFIG_ISOTP_FAST_MAX_BINDINGS + 1 poll events (struct k_poll_event) at
 * all times.
 *
 * Without CONFIG_USERSPACE it has no effect, and returns 0.
 *
 * @param can_dev The CAN controller that the thread is to use.
 * @param thread The thread.
 *
 * @retval 0 on success.
 * @retval -ESRCH if the thread does not exist: it has yet to be created, or has ended.
 *         Nothing has been done.
 */
int thingset_can_grant_access(const struct device *can_dev, k_tid_t thread);

#ifdef __cplusplus
}
#endif

#endif /* THINGSET_CAN_ACCESS_H_ */
