/*
 * Copyright (c) 2026 Brill Power
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef THINGSET_CAN_KERNEL_OBJECTS_H_
#define THINGSET_CAN_KERNEL_OBJECTS_H_

/**
 * @file
 * The kernel objects of the CAN transport: see can_kernel_objects.c for why they are
 * here. Users of a pooled object keep its state in an array of their own, by index.
 */

#include <canbus/can_sender.h>
#include <zephyr/drivers/can.h>
#include <zephyr/kernel.h>

#ifdef __cplusplus
extern "C" {
#endif

/* forward declared: the header's name differs between Zephyr releases */
struct net_buf;

/* CAN sender */

struct can_sender_item
{
    const struct device *dev;
    can_sender_callback_t callback;
    void *user_data;
    struct can_frame frame;
};

extern struct k_thread can_sender_thread;
K_THREAD_STACK_DECLARE(can_sender_stack, CONFIG_THINGSET_PLUS_PLUS_CAN_SENDER_THREAD_STACK_SIZE);
extern struct k_mutex can_sender_start_lock;
/** Queue of struct can_sender_item */
extern struct k_msgq can_sender_queue;
/** One per caller waiting in can_sender_send() */
extern struct k_sem can_sender_waiter_sems[CONFIG_THINGSET_PLUS_PLUS_CAN_SENDER_MAX_WAITERS];

/* CAN receiver */

extern struct k_thread can_receiver_thread;
K_THREAD_STACK_DECLARE(can_receiver_stack, CONFIG_THINGSET_PLUS_PLUS_CAN_RECEIVER_THREAD_STACK_SIZE);
/** Held while a callback runs, and while a filter is added or removed */
extern struct k_mutex can_receiver_lock;
/** Queues of struct can_frame, one per filter */
extern struct k_msgq can_receiver_msgqs[CONFIG_THINGSET_PLUS_PLUS_CAN_RECEIVER_MAX_FILTERS];

/* CAN listeners (subscriptions) */

extern struct k_thread can_listener_threads[CONFIG_THINGSET_PLUS_PLUS_CAN_MAX_SUBSCRIPTIONS];
K_THREAD_STACK_ARRAY_DECLARE(can_listener_stacks, CONFIG_THINGSET_PLUS_PLUS_CAN_MAX_SUBSCRIPTIONS,
                             CONFIG_THINGSET_PLUS_PLUS_CAN_SUBSCRIPTION_THREAD_STACK_SIZE);
/** Queues of struct can_frame, one per listener */
extern struct k_msgq can_listener_msgqs[CONFIG_THINGSET_PLUS_PLUS_CAN_MAX_SUBSCRIPTIONS];

/* ISO-TP */

extern struct k_thread isotp_fast_thread;
K_THREAD_STACK_DECLARE(isotp_fast_thread_stack, CONFIG_ISOTP_FAST_THREAD_STACK_SIZE);
/** Guards the transfer lists of the bound contexts. Never held while a callback runs. */
extern struct k_mutex isotp_fast_ctx_lock;
/** Given when the state machine of a context is due to run */
extern struct k_sem isotp_fast_work_sem;
/** Held by the ISO-TP thread while it runs a state machine */
extern struct k_mutex isotp_fast_work_lock;
/** Guards the assignment of queues to contexts, and the processing of a frame */
extern struct k_mutex isotp_fast_rx_queues_lock;
/** Queues of struct can_frame, one per bound context */
extern struct k_msgq isotp_fast_rx_msgqs[CONFIG_ISOTP_FAST_MAX_BINDINGS];

#if defined(CONFIG_ISOTP_FAST_PER_FRAME_DISPATCH) || defined(CONFIG_ISOTP_FAST_BLOCKING_RECEIVE)
/** Queues of struct net_buf *, one per receive context */
extern struct k_msgq isotp_fast_recv_msgqs[CONFIG_ISOTP_FAST_RX_BUF_COUNT];
#endif

#ifdef CONFIG_ISOTP_FAST_BLOCKING_RECEIVE
/** One per caller waiting in isotp_fast_recv() */
extern struct k_sem isotp_fast_await_sems[CONFIG_ISOTP_FAST_RX_BUF_COUNT];
#endif

/* ThingSet over CAN */

extern struct k_mutex thingset_can_bind_lock;
/** One per client transport, each of which needs an ISO-TP binding */
extern struct k_sem thingset_can_response_sems[CONFIG_ISOTP_FAST_MAX_BINDINGS];

#ifdef __cplusplus
}
#endif

#endif /* THINGSET_CAN_KERNEL_OBJECTS_H_ */
