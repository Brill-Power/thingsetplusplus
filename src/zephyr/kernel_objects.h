/*
 * Copyright (c) 2026 Brill Power
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef THINGSET_KERNEL_OBJECTS_H_
#define THINGSET_KERNEL_OBJECTS_H_

/**
 * @file
 * What the transports share of the kernel in user mode. Built into thingset++_kernel
 * with the kernel objects of each transport: see can_kernel_objects.c.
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
 * Assigns a thread the resource pool of the transports, unless it has one. To be called
 * in supervisor mode. Without CONFIG_USERSPACE it does nothing.
 *
 * @retval 0 on success
 * @retval -ESRCH if the thread does not exist: the kernel would replace the pool with
 *         that of its creator when it sets the thread up
 */
int thingset_thread_provide_resource_pool(k_tid_t thread);

#ifdef __cplusplus
}
#endif

#endif /* THINGSET_KERNEL_OBJECTS_H_ */
