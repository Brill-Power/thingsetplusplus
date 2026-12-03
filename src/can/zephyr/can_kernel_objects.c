/*
 * Copyright (c) 2026 Brill Power
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The kernel objects of the CAN transport. For a user thread to use one, Zephyr needs
 * it to be:
 *
 * - a global that the build can find, which one inside a C++ object is not;
 * - outside the memory that user threads can access, which the data of the thingset++
 *   library is not: hence a library of their own;
 * - initialised, which a user thread cannot do for a queue: hence the pools below are
 *   initialised at build time, in the kernel's sections for static objects.
 *
 * Only kernel objects and queue buffers belong here.
 */

#include "can_kernel_objects.h"
#include <zephyr/sys/iterable_sections.h>
#include <zephyr/sys/util.h>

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

/* CAN sender */

struct k_thread can_sender_thread;
K_THREAD_STACK_DEFINE(can_sender_stack, CONFIG_THINGSET_PLUS_PLUS_CAN_SENDER_THREAD_STACK_SIZE);
K_MUTEX_DEFINE(can_sender_start_lock);
K_MSGQ_DEFINE(can_sender_queue, sizeof(struct can_sender_item), CONFIG_THINGSET_PLUS_PLUS_CAN_SENDER_QUEUE_DEPTH, 4);
SEM_ARRAY_DEFINE(can_sender_waiter_sems, CONFIG_THINGSET_PLUS_PLUS_CAN_SENDER_MAX_WAITERS);

/* CAN receiver */

struct k_thread can_receiver_thread;
K_THREAD_STACK_DEFINE(can_receiver_stack, CONFIG_THINGSET_PLUS_PLUS_CAN_RECEIVER_THREAD_STACK_SIZE);
K_MUTEX_DEFINE(can_receiver_lock);
MSGQ_ARRAY_DEFINE(can_receiver_msgqs, CONFIG_THINGSET_PLUS_PLUS_CAN_RECEIVER_MAX_FILTERS, struct can_frame,
                  CONFIG_THINGSET_PLUS_PLUS_CAN_RECEIVER_QUEUE_DEPTH);

/* CAN listeners (subscriptions) */

struct k_thread can_listener_threads[CONFIG_THINGSET_PLUS_PLUS_CAN_MAX_SUBSCRIPTIONS];
K_THREAD_STACK_ARRAY_DEFINE(can_listener_stacks, CONFIG_THINGSET_PLUS_PLUS_CAN_MAX_SUBSCRIPTIONS,
                            CONFIG_THINGSET_PLUS_PLUS_CAN_SUBSCRIPTION_THREAD_STACK_SIZE);
MSGQ_ARRAY_DEFINE(can_listener_msgqs, CONFIG_THINGSET_PLUS_PLUS_CAN_MAX_SUBSCRIPTIONS, struct can_frame,
                  CONFIG_THINGSET_PLUS_PLUS_CAN_SUBSCRIPTION_QUEUE_DEPTH);

/* ISO-TP */

struct k_thread isotp_fast_thread;
K_THREAD_STACK_DEFINE(isotp_fast_thread_stack, CONFIG_ISOTP_FAST_THREAD_STACK_SIZE);
K_MUTEX_DEFINE(isotp_fast_ctx_lock);
K_SEM_DEFINE(isotp_fast_work_sem, 0, 1);
K_MUTEX_DEFINE(isotp_fast_work_lock);
K_MUTEX_DEFINE(isotp_fast_rx_queues_lock);
MSGQ_ARRAY_DEFINE(isotp_fast_rx_msgqs, CONFIG_ISOTP_FAST_MAX_BINDINGS, struct can_frame,
                  CONFIG_ISOTP_FAST_RX_QUEUE_DEPTH);

#if defined(CONFIG_ISOTP_FAST_PER_FRAME_DISPATCH) || defined(CONFIG_ISOTP_FAST_BLOCKING_RECEIVE)
MSGQ_ARRAY_DEFINE(isotp_fast_recv_msgqs, CONFIG_ISOTP_FAST_RX_BUF_COUNT, struct net_buf *,
                  CONFIG_ISOTP_FAST_RX_MAX_PACKET_COUNT);
#endif

#ifdef CONFIG_ISOTP_FAST_BLOCKING_RECEIVE
SEM_ARRAY_DEFINE(isotp_fast_await_sems, CONFIG_ISOTP_FAST_RX_BUF_COUNT);
#endif

/* ThingSet over CAN */

K_MUTEX_DEFINE(thingset_can_bind_lock);
SEM_ARRAY_DEFINE(thingset_can_response_sems, CONFIG_ISOTP_FAST_MAX_BINDINGS);
