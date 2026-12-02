/*
 * Copyright (c) 2026 Brill Power
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef THINGSET_CAN_KERNEL_OBJECTS_H_
#define THINGSET_CAN_KERNEL_OBJECTS_H_

/**
 * @file
 * @brief The kernel objects of the CAN transport
 *
 * Every thread, stack, queue, semaphore and mutex that the CAN transport uses is
 * defined in can_kernel_objects.c, which says why. The code that uses an object from a
 * pool keeps what it needs to know about it (in use or not, whose it is, ...) in an
 * array of its own, with the same index.
 */

#include <canbus/can_sender.h>
#include <zephyr/drivers/can.h>
#include <zephyr/kernel.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Only pointers to network buffers are kept here. The header that defines them has a
 * different name from one Zephyr release to another. */
struct net_buf;

/*
 * CAN sender
 */

/** What the sender thread is asked to send */
struct can_sender_item
{
    const struct device *dev;
    can_sender_callback_t callback;
    void *user_data;
    struct can_frame frame;
};

extern struct k_thread can_sender_thread;
K_THREAD_STACK_DECLARE(can_sender_stack, CONFIG_THINGSET_PLUS_PLUS_CAN_SENDER_THREAD_STACK_SIZE);
/** Guards the start of the sender thread */
extern struct k_mutex can_sender_start_lock;
/** Queue of struct can_sender_item */
extern struct k_msgq can_sender_queue;
/** On which the callers of can_sender_send() wait for their frame */
extern struct k_sem can_sender_waiter_sems[CONFIG_THINGSET_PLUS_PLUS_CAN_SENDER_MAX_WAITERS];

/*
 * CAN receiver
 */

extern struct k_thread can_receiver_thread;
K_THREAD_STACK_DECLARE(can_receiver_stack, CONFIG_THINGSET_PLUS_PLUS_CAN_RECEIVER_THREAD_STACK_SIZE);
/** Held while a callback runs, and while a filter is added or removed */
extern struct k_mutex can_receiver_lock;
/** Queues of struct can_frame, one per filter */
extern struct k_msgq can_receiver_msgqs[CONFIG_THINGSET_PLUS_PLUS_CAN_RECEIVER_MAX_FILTERS];

/*
 * CAN listeners (subscriptions)
 */

extern struct k_thread can_listener_threads[CONFIG_THINGSET_PLUS_PLUS_CAN_MAX_SUBSCRIPTIONS];
K_THREAD_STACK_ARRAY_DECLARE(can_listener_stacks, CONFIG_THINGSET_PLUS_PLUS_CAN_MAX_SUBSCRIPTIONS,
                             CONFIG_THINGSET_PLUS_PLUS_CAN_SUBSCRIPTION_THREAD_STACK_SIZE);
/** Queues of struct can_frame, one per listener */
extern struct k_msgq can_listener_msgqs[CONFIG_THINGSET_PLUS_PLUS_CAN_MAX_SUBSCRIPTIONS];

/*
 * ISO-TP
 */

extern struct k_thread isotp_fast_thread;
K_THREAD_STACK_DECLARE(isotp_fast_thread_stack, CONFIG_ISOTP_FAST_THREAD_STACK_SIZE);
/**
 * Guards isotp_send_ctx_list of every bound context. The ISO-TP thread and the callers of
 * isotp_fast_send() both change them. Never held while a callback runs.
 */
extern struct k_mutex isotp_fast_send_lists_lock;
/** Guards isotp_recv_ctx_list of every bound context. Never held while a callback runs. */
extern struct k_mutex isotp_fast_recv_lists_lock;
/** Tells the ISO-TP thread that the state machine of some context is due to run */
extern struct k_sem isotp_fast_work_sem;
/** Held by the ISO-TP thread while it runs a state machine */
extern struct k_mutex isotp_fast_work_lock;
/** Guards the assignment of queues to contexts, and the processing of a frame */
extern struct k_mutex isotp_fast_rx_queues_lock;
/** Queues of struct can_frame, one per bound context */
extern struct k_msgq isotp_fast_rx_msgqs[CONFIG_ISOTP_FAST_MAX_BINDINGS];

#if defined(CONFIG_ISOTP_FAST_PER_FRAME_DISPATCH) || defined(CONFIG_ISOTP_FAST_BLOCKING_RECEIVE)
/** Queues of struct net_buf *, the received pieces of a message; one per receive context */
extern struct k_msgq isotp_fast_recv_msgqs[CONFIG_ISOTP_FAST_RX_BUF_COUNT];
#endif

#ifdef CONFIG_ISOTP_FAST_BLOCKING_RECEIVE
/** On which the callers of isotp_fast_recv() wait for a message to start */
extern struct k_sem isotp_fast_await_sems[CONFIG_ISOTP_FAST_RX_BUF_COUNT];
#endif

/*
 * Threads in user mode
 */

#ifdef CONFIG_USERSPACE
/** From which the kernel takes what it needs to serve the threads that wait on several
 * queues at once, when they are user threads. See can_kernel_objects.c. */
extern struct k_heap thingset_can_resource_heap;
#endif

/*
 * ThingSet over CAN
 */

/** Guards the claiming of a node address */
extern struct k_mutex thingset_can_bind_lock;
/** On which client transports wait for their response. A transport needs an ISO-TP
 * binding to be of any use, so there are as many as there can be bindings. */
extern struct k_sem thingset_can_response_sems[CONFIG_ISOTP_FAST_MAX_BINDINGS];

#ifdef __cplusplus
}
#endif

#endif /* THINGSET_CAN_KERNEL_OBJECTS_H_ */
