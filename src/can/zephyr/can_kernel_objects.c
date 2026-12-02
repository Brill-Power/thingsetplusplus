/*
 * Copyright (c) 2026 Brill Power
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The kernel objects of the CAN transport.
 *
 * They are all here, in a file that is built into a library of its own, because of
 * what Zephyr asks of a kernel object that a user thread is to use:
 *
 * - It must be a global that the build can find. One inside a C++ object is not.
 *
 * - It must not be in memory that user threads can access. An application that runs
 *   ThingSet++ in user threads gives them access to the data of the ThingSet++ library
 *   as a whole, and Zephyr ignores a kernel object that it finds there. The data of
 *   this library is left where the kernel keeps its own.
 *
 * - A queue or a semaphore must be set up before a user thread can use it, and a user
 *   thread cannot set up a queue. Those of the pools below are therefore set up at
 *   build time and placed with the kernel's other static objects, which is what marks
 *   them as set up.
 *
 * Nothing but kernel objects and the memory that they manage belongs in this file.
 */

#include "can_kernel_objects.h"
#include <zephyr/sys/iterable_sections.h>
#include <zephyr/sys/util.h>

/* An array of message queues, each with room for 'depth' items of 'item_type' */
#define MSGQ_ARRAY_ELEMENT(i, name, item_size, depth)                                                                  \
    Z_MSGQ_INITIALIZER(name[i], (char *)name##_buffers[i], item_size, depth)

#define MSGQ_ARRAY_DEFINE(name, count, item_type, depth)                                                               \
    static item_type name##_buffers[count][depth];                                                                     \
    STRUCT_SECTION_ITERABLE_ARRAY(                                                                                     \
        k_msgq, name, count) = { LISTIFY(count, MSGQ_ARRAY_ELEMENT, (, ), name, sizeof(item_type), depth) }

/* An array of binary semaphores, none of them available to start with */
#define SEM_ARRAY_ELEMENT(i, name) Z_SEM_INITIALIZER(name[i], 0, 1)

#define SEM_ARRAY_DEFINE(name, count)                                                                                  \
    STRUCT_SECTION_ITERABLE_ARRAY(k_sem, name, count) = { LISTIFY(count, SEM_ARRAY_ELEMENT, (, ), name) }

/*
 * CAN sender
 */

struct k_thread can_sender_thread;
K_THREAD_STACK_DEFINE(can_sender_stack, CONFIG_THINGSET_PLUS_PLUS_CAN_SENDER_THREAD_STACK_SIZE);
K_MUTEX_DEFINE(can_sender_start_lock);
K_MSGQ_DEFINE(can_sender_queue, sizeof(struct can_sender_item), CONFIG_THINGSET_PLUS_PLUS_CAN_SENDER_QUEUE_DEPTH, 4);
SEM_ARRAY_DEFINE(can_sender_waiter_sems, CONFIG_THINGSET_PLUS_PLUS_CAN_SENDER_MAX_WAITERS);

/*
 * CAN receiver
 */

struct k_thread can_receiver_thread;
K_THREAD_STACK_DEFINE(can_receiver_stack, CONFIG_THINGSET_PLUS_PLUS_CAN_RECEIVER_THREAD_STACK_SIZE);
K_MUTEX_DEFINE(can_receiver_lock);
MSGQ_ARRAY_DEFINE(can_receiver_msgqs, CONFIG_THINGSET_PLUS_PLUS_CAN_RECEIVER_MAX_FILTERS, struct can_frame,
                  CONFIG_THINGSET_PLUS_PLUS_CAN_RECEIVER_QUEUE_DEPTH);

/*
 * CAN listeners (subscriptions)
 */

struct k_thread can_listener_threads[CONFIG_THINGSET_PLUS_PLUS_CAN_MAX_SUBSCRIPTIONS];
K_THREAD_STACK_ARRAY_DEFINE(can_listener_stacks, CONFIG_THINGSET_PLUS_PLUS_CAN_MAX_SUBSCRIPTIONS,
                            CONFIG_THINGSET_PLUS_PLUS_CAN_SUBSCRIPTION_THREAD_STACK_SIZE);
MSGQ_ARRAY_DEFINE(can_listener_msgqs, CONFIG_THINGSET_PLUS_PLUS_CAN_MAX_SUBSCRIPTIONS, struct can_frame,
                  CONFIG_THINGSET_PLUS_PLUS_CAN_SUBSCRIPTION_QUEUE_DEPTH);

/*
 * ISO-TP
 */

struct k_thread isotp_fast_thread;
K_THREAD_STACK_DEFINE(isotp_fast_thread_stack, CONFIG_ISOTP_FAST_THREAD_STACK_SIZE);
K_MUTEX_DEFINE(isotp_fast_send_lists_lock);
K_MUTEX_DEFINE(isotp_fast_recv_lists_lock);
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

/*
 * Threads in user mode
 *
 * The receiver thread and the ISO-TP thread each wait on several queues at once, with
 * k_poll(). For a user thread the kernel works on a copy of the events that are waited
 * on, which it takes from the resource pool of the thread for as long as the call
 * lasts. This is that pool. It has room for one call by each of the two threads, which
 * is all that is ever asked of it: neither makes a second call before its first has
 * returned.
 */

#ifdef CONFIG_USERSPACE
/* The copy, the reference to the pool that the kernel keeps with it, and what the heap
 * needs to keep track of a block */
#define POLL_COPY_SIZE(events) (ROUND_UP((events) * sizeof(struct k_poll_event) + sizeof(void *), 8) + 8)

/* What the heap needs for itself, with a little to spare */
#define RESOURCE_HEAP_OVERHEAD 96

K_HEAP_DEFINE(thingset_can_resource_heap,
              POLL_COPY_SIZE(CONFIG_THINGSET_PLUS_PLUS_CAN_RECEIVER_MAX_FILTERS)
                  + POLL_COPY_SIZE(CONFIG_ISOTP_FAST_MAX_BINDINGS + 1) + RESOURCE_HEAP_OVERHEAD);
#endif

/*
 * ThingSet over CAN
 */

K_MUTEX_DEFINE(thingset_can_bind_lock);
SEM_ARRAY_DEFINE(thingset_can_response_sems, CONFIG_ISOTP_FAST_MAX_BINDINGS);
