/*
 * Copyright (c) 2026 Brill Power
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef THINGSET_KERNEL_OBJECTS_H_
#define THINGSET_KERNEL_OBJECTS_H_

/**
 * @file
 * @brief What the transports share for user-mode threads
 *
 * Each transport's kernel objects are in files of their own (can_kernel_objects.c, ...).
 * All of them are built into the thingset++_kernel library, which keeps them outside
 * the memory that user threads can access.
 */

#include <zephyr/kernel.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifdef CONFIG_USERSPACE
/** Resource pool for the threads of the transports: see kernel_objects.c */
extern struct k_heap thingset_resource_heap;
#endif

/**
 * Assigns the transports' resource pool to a thread, unless the thread already has a
 * pool. Call it in supervisor mode. Without CONFIG_USERSPACE it does nothing.
 *
 * @retval 0 on success
 * @retval -ESRCH if the thread does not exist: it is not yet created, or has ended
 */
int thingset_thread_provide_resource_pool(k_tid_t thread);

#ifdef __cplusplus
}
#endif

#endif /* THINGSET_KERNEL_OBJECTS_H_ */
