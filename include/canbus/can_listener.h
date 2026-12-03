/*
 * Copyright (c) 2026 Brill Power
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef CANBUS_CAN_LISTENER_H_
#define CANBUS_CAN_LISTENER_H_

/**
 * @file
 * A thread per CAN filter, for listeners too slow to share the receiver thread.
 * Threads, stacks and queues come from a fixed pool: a kernel object has to be known
 * to the build to be usable from user mode.
 */

#include <zephyr/drivers/can.h>
#include <zephyr/kernel.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Thread entry of a listener. Must return once @ref can_listener_receive returns
 * -ECANCELED.
 */
typedef void (*can_listener_entry_t)(int id, void *user_data);

/**
 * Starts a thread that receives the frames passing a filter.
 *
 * @return the ID of the listener (0 or greater), or a negative error code
 * @retval -ENOMEM if all listeners are in use (see
 *         CONFIG_THINGSET_PLUS_PLUS_CAN_MAX_SUBSCRIPTIONS)
 * @retval -EPERM if the caller is a user thread of lower priority than the listener's
 * @retval -ENOSPC if the controller has no filter left
 * @retval -ENOTSUP if the controller does not support the filter type
 */
int can_listener_start(const struct device *dev, const struct can_filter *filter,
                       can_listener_entry_t entry, void *user_data);

/**
 * Waits for the next frame. To be called from the listener's thread.
 *
 * @retval 0 if a frame was received
 * @retval -EAGAIN if none arrived in time
 * @retval -ECANCELED if the listener is being stopped
 */
int can_listener_receive(int id, struct can_frame *frame, k_timeout_t timeout);

/**
 * Stops a listener and waits for its thread to return. The thread finishes the frame
 * it is handling first, so the caller must not hold anything that needs. Called from
 * the listener's own thread, it ends the thread and does not return. A negative ID is
 * ignored.
 */
void can_listener_stop(int id);

#ifdef __cplusplus
}
#endif

#endif /* CANBUS_CAN_LISTENER_H_ */
