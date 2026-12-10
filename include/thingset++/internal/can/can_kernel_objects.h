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
 * declared here and defined in can_kernel_objects.c, which explains why. Those of
 * ISO-TP are in isotp_fast_kernel_objects.h. Code that takes an object from one of the
 * arrays keeps the object's state (in use, owner, ...) in an array of its own, at the
 * same index.
 */

#include <canbus/can_sender.h>
#include <zephyr/drivers/can.h>
#include <zephyr/kernel.h>

#ifdef __cplusplus
extern "C" {
#endif

/* All the objects declared below are defined in can_kernel_objects.c */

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

/* Resource pool for user threads */

#ifdef CONFIG_USERSPACE
/** The kernel allocates from this when a user thread of the transport calls k_poll() */
extern struct k_heap thingset_can_resource_heap;
#endif

/* ThingSet over CAN */

/** Guards the claiming of a node address */
extern struct k_mutex thingset_can_bind_lock;
/** Client transports wait on these for their response. Each connected transport has an
 * ISO-TP binding, so there is one semaphore per binding. */
extern struct k_sem thingset_can_response_sems[CONFIG_ISOTP_FAST_MAX_BINDINGS];

#ifdef __cplusplus
}
#endif

#endif /* THINGSET_CAN_KERNEL_OBJECTS_H_ */
