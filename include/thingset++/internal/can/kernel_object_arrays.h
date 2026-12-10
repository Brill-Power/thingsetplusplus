/*
 * Copyright (c) 2026 Brill Power
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef THINGSET_KERNEL_OBJECT_ARRAYS_H_
#define THINGSET_KERNEL_OBJECT_ARRAYS_H_

/**
 * @file
 * @brief Defines arrays of kernel objects that are initialised at build time
 */

#include <zephyr/kernel.h>
#include <zephyr/sys/iterable_sections.h>
#include <zephyr/sys/util.h>

/* An array of message queues, each with room for 'depth' items of 'item_type' */
#define MSGQ_ARRAY_ELEMENT(i, name, item_size, depth)                                                                  \
    Z_MSGQ_INITIALIZER(name[i], (char *)name##_buffers[i], item_size, depth)

#define MSGQ_ARRAY_DEFINE(name, count, item_type, depth)                                                               \
    static item_type name##_buffers[count][depth];                                                                     \
    STRUCT_SECTION_ITERABLE_ARRAY(                                                                                     \
        k_msgq, name, count) = { LISTIFY(count, MSGQ_ARRAY_ELEMENT, (, ), name, sizeof(item_type), depth) }

/* binary semaphores, initially taken */
#define SEM_ARRAY_ELEMENT(i, name) Z_SEM_INITIALIZER(name[i], 0, 1)

#define SEM_ARRAY_DEFINE(name, count)                                                                                  \
    STRUCT_SECTION_ITERABLE_ARRAY(k_sem, name, count) = { LISTIFY(count, SEM_ARRAY_ELEMENT, (, ), name) }

#endif /* THINGSET_KERNEL_OBJECT_ARRAYS_H_ */
