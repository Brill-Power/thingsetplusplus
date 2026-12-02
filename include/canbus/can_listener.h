/*
 * Copyright (c) 2026 Brill Power
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef CANBUS_CAN_LISTENER_H_
#define CANBUS_CAN_LISTENER_H_

/**
 * @file
 * A thread of its own for the frames that pass a CAN filter.
 *
 * For a listener whose handling of a frame may take its time, and which should
 * therefore not share the receiver thread (see can_receiver.h). The driver queues the
 * frames; the listener's thread takes them from the queue as it gets to them.
 *
 * The thread, its stack and the queue are taken from a fixed number that are defined
 * here: kernel objects have to be known to the build to be of use to an unprivileged
 * thread, which those inside an object of the caller's are not.
 */

#include <zephyr/drivers/can.h>
#include <zephyr/kernel.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * What the thread of a listener runs. Expected to call @ref can_listener_receive in a
 * loop, and to return when that returns -ECANCELED: the listener is being stopped, and
 * @ref can_listener_stop waits for the thread to have returned.
 *
 * @param id The ID of the listener.
 * @param user_data As passed to @ref can_listener_start.
 */
typedef void (*can_listener_entry_t)(int id, void *user_data);

/**
 * Starts a thread, and has the frames that pass a filter queued for it.
 *
 * @param dev The CAN device.
 * @param filter The filter.
 * @param entry What the thread runs.
 * @param user_data Passed to @p entry.
 *
 * @retval the non-negative ID of the listener
 * @retval -ENOMEM if all listeners are in use (see
 *         CONFIG_THINGSET_PLUS_PLUS_CAN_MAX_SUBSCRIPTIONS)
 * @retval -EPERM if the caller, a user thread, is of a lower priority than the thread
 *         of the listener
 * @retval other The error from can_add_rx_filter_msgq(), such as -ENOSPC if the
 *         controller has no filter left.
 */
int can_listener_start(const struct device *dev, const struct can_filter *filter,
                       can_listener_entry_t entry, void *user_data);

/**
 * Waits for the next frame of a listener. To be called from its thread.
 *
 * @retval 0 if a frame was received
 * @retval -EAGAIN if none arrived in time
 * @retval -ECANCELED if the listener is being stopped: the thread is to return from its
 *         entry function
 */
int can_listener_receive(int id, struct can_frame *frame, k_timeout_t timeout);

/**
 * Removes the filter of a listener, has its thread return from its entry function, and
 * waits for it to have done so. The thread finishes what it is doing with a frame
 * first, so the caller must not hold anything that this needs.
 *
 * Called from the thread of the listener itself, which cannot be waited for, it ends
 * the thread on the spot and does not return; the listener is then not available again.
 *
 * @param id The ID of the listener. A negative one is ignored.
 */
void can_listener_stop(int id);

#ifdef __cplusplus
}
#endif

#endif /* CANBUS_CAN_LISTENER_H_ */
