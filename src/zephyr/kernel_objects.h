/*
 * Copyright (c) 2026 Brill Power
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef THINGSET_KERNEL_OBJECTS_H_
#define THINGSET_KERNEL_OBJECTS_H_

/**
 * @file
 * @brief What the transports share of the kernel when their threads are user threads
 *
 * The kernel objects of each transport are in a file of its own (can_kernel_objects.c,
 * ...), and all of them in a library of their own, thingset++_kernel: see there for why.
 */

#include <zephyr/kernel.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifdef CONFIG_USERSPACE
/** From which the kernel takes what it needs to serve the threads of the transports
 * that wait on several things at once, when they are user threads. See
 * kernel_objects.c. */
extern struct k_heap thingset_resource_heap;
#endif

/**
 * Makes sure that a thread which is about to be given the use of a transport has a
 * resource pool: its own, if it has been assigned one, and that of the transports
 * otherwise. To be called in supervisor mode.
 *
 * Without CONFIG_USERSPACE it has no effect, and returns 0.
 *
 * @retval 0 on success.
 * @retval -ESRCH if the thread does not exist: it has yet to be created, or has ended.
 *         The kernel gives a thread the resource pool of its creator when it sets the
 *         thread up, whatever the thread was assigned before, so there is nothing that
 *         could be done for it.
 */
int thingset_thread_provide_resource_pool(k_tid_t thread);

#ifdef __cplusplus
}
#endif

#endif /* THINGSET_KERNEL_OBJECTS_H_ */
