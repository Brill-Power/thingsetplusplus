/*
 * Copyright (c) 2026 Brill Power
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef THINGSET_CAN_ACCESS_H_
#define THINGSET_CAN_ACCESS_H_

/**
 * @file
 * ThingSet over CAN from user-mode threads (CONFIG_USERSPACE).
 *
 * Besides @ref thingset_can_grant_access, the application has to see to it that:
 * - the data of the thingset++ library is in a partition of the thread's memory domain;
 * - the thread that first calls bind, listen, connect or subscribe, which starts the
 *   transport's threads, is of the same or a higher priority than they are, and has
 *   been granted whatever the application's callbacks use: they inherit its access;
 * - nothing handed to the transport lives on a stack (interfaces, transports, servers,
 *   buffers, ISO-TP options): a user thread cannot reach the stack of another;
 * - the C library's heap has room for a decoder per node subscribed to (see
 *   CONFIG_COMMON_LIBC_MALLOC_ARENA_SIZE).
 */

#include <zephyr/device.h>
#include <zephyr/kernel.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Grants a thread access to the kernel objects of the CAN transport and to a
 * controller, and assigns it a resource pool. A thread that already has a pool keeps
 * it: that pool then needs room for CONFIG_THINGSET_PLUS_PLUS_CAN_RECEIVER_MAX_FILTERS
 * plus CONFIG_ISOTP_FAST_MAX_BINDINGS + 1 poll events (struct k_poll_event).
 *
 * To be called in supervisor mode, once per controller, after the thread is created
 * and before it first uses the transport: a K_THREAD_DEFINE thread exists once main()
 * runs. The grant ends with the thread. Without CONFIG_USERSPACE it does nothing.
 *
 * @retval 0 on success
 * @retval -ESRCH if the thread does not exist
 */
int thingset_can_grant_access(const struct device *can_dev, k_tid_t thread);

#ifdef __cplusplus
}
#endif

#endif /* THINGSET_CAN_ACCESS_H_ */
