/*
 * Copyright (c) 2026 Brill Power
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The kernel objects of the CAN transport: its threads, stacks, queues, semaphores and
 * mutexes. Zephyr only lets a user thread use a kernel object that is:
 *
 * - a global variable, because the build finds kernel objects by scanning the globals,
 *   and does not look inside C++ classes;
 * - outside the memory that user threads can access. The data of the thingset++ library
 *   is in such memory, so this file is built into a separate library,
 *   thingset++_kernel;
 * - initialised. A user thread cannot call k_msgq_init(), so the queues and semaphores
 *   below are initialised at build time, in the kernel's sections for static objects.
 *
 * Put only kernel objects and their buffers in this file. Those of ISO-TP are in
 * isotp_fast_kernel_objects.c, for the same reasons.
 */

#include <thingset++/internal/can/can_kernel_objects.h>
#include <thingset++/internal/can/kernel_object_arrays.h>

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

/* Resource pool for user threads */

#ifdef CONFIG_USERSPACE
/* Heap space that one k_poll() call by a user thread takes: the kernel's copy of the
 * events, the pointer to the heap that the kernel stores in front of the copy, and the
 * heap's header for the block (8 bytes at most), in the heap's units of 8 bytes. */
#define POLL_COPY_SIZE(events) (ROUND_UP((events) * sizeof(struct k_poll_event) + sizeof(void *), 8) + 8)

/* The heap's own bookkeeping: a header of 16 bytes (40 with CONFIG_SYS_HEAP_RUNTIME_STATS
 * on a 64-bit CPU), 4 bytes for each free list, of which a heap of up to 2 KB has 8 at
 * most, and up to 16 bytes for the end marker and alignment. That is 88 bytes at most. */
#define RESOURCE_HEAP_OVERHEAD 96

/* When a user thread calls k_poll(), the kernel copies the events into memory from the
 * thread's resource pool until the call returns. The receiver thread and the ISO-TP
 * thread each call k_poll() on all their queues, one call at a time, so this heap has
 * room for one call by each. thingset_can_grant_access() assigns it as the pool. */
K_HEAP_DEFINE(thingset_can_resource_heap,
              POLL_COPY_SIZE(CONFIG_THINGSET_PLUS_PLUS_CAN_RECEIVER_MAX_FILTERS)
                  + POLL_COPY_SIZE(CONFIG_ISOTP_FAST_MAX_BINDINGS + 1) + RESOURCE_HEAP_OVERHEAD);
#endif

/* ThingSet over CAN */

K_MUTEX_DEFINE(thingset_can_bind_lock);
SEM_ARRAY_DEFINE(thingset_can_response_sems, CONFIG_ISOTP_FAST_MAX_BINDINGS);
