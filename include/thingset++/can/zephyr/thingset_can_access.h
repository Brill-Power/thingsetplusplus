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
 * @ref thingset_can_grant_access grants a thread access to all of them, and to the CAN
 * controller.
 *
 * What else the thread needs is for the application to arrange:
 *
 * - The data of ThingSet++ (the thingset++ library) has to be in a partition of the
 *   thread's memory domain.
 * - The transport starts its own threads when it is first used, that is in the bind,
 *   listen, connect and subscribe calls. Started by a user thread, they are user
 *   threads in the same memory domain and with the access that thread has at that
 *   moment: whatever the application's callbacks use has to have been granted to it
 *   by then.
 * - Zephyr does not let a user thread start a thread of a higher priority than its
 *   own, so the thread that makes these calls must be of the same or a higher priority
 *   than the threads of the transport
 *   (CONFIG_THINGSET_PLUS_PLUS_CAN_SENDER_THREAD_PRIORITY,
 *   CONFIG_THINGSET_PLUS_PLUS_CAN_RECEIVER_THREAD_PRIORITY,
 *   CONFIG_THINGSET_PLUS_PLUS_CAN_SUBSCRIPTION_THREAD_PRIORITY and
 *   CONFIG_ISOTP_FAST_THREAD_PRIORITY). If it is not, the calls fail.
 */

#include <zephyr/device.h>
#include <zephyr/kernel.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Grants a thread access to the kernel objects of the CAN transport and to a CAN
 * controller.
 *
 * It does nothing else: no thread is started, and no memory is made accessible.
 *
 * To be called from a thread in supervisor mode, or before the kernel has started any
 * thread. The thread it is called for need not have been started. Access ends with
 * the thread: for a thread that is started anew, it has to be granted anew. Call it
 * once for each controller that the thread uses.
 *
 * Without CONFIG_USERSPACE it has no effect.
 *
 * @param can_dev The CAN controller that the thread is to use.
 * @param thread The thread.
 */
void thingset_can_grant_access(const struct device *can_dev, k_tid_t thread);

#ifdef __cplusplus
}
#endif

#endif /* THINGSET_CAN_ACCESS_H_ */
