/*
 * Copyright (c) 2026 Brill Power
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef CANBUS_CAN_RECEIVER_H_
#define CANBUS_CAN_RECEIVER_H_

/**
 * @file
 * Hands received CAN frames to callbacks in a thread. A user thread cannot register
 * the interrupt-context callback that can_add_rx_filter() takes.
 */

#include <zephyr/drivers/can.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Called with a frame that passed the filter. Runs in the receiver thread, and should
 * not hold it up: the frames of every filter wait on it.
 *
 * @param frame The frame.
 * @param user_data As passed to @ref can_receiver_add_filter.
 */
typedef void (*can_receiver_callback_t)(const struct can_frame *frame, void *user_data);

/**
 * Has the frames that pass a filter handed to a callback.
 *
 * @param dev The CAN device.
 * @param filter The filter.
 * @param callback Called for every frame that passes.
 * @param user_data Passed to the callback.
 *
 * @retval the non-negative ID of the filter, for @ref can_receiver_remove_filter
 * @retval -ENOMEM if all the filters of the receiver are in use (see
 *         CONFIG_THINGSET_PLUS_PLUS_CAN_RECEIVER_MAX_FILTERS)
 * @retval -EPERM if the receiver thread had yet to be started and the caller, a user
 *         thread, is of a lower priority than it
 * @retval other The error from can_add_rx_filter_msgq(), such as -ENOSPC if the
 *         controller has no filter left.
 */
int can_receiver_add_filter(const struct device *dev, const struct can_filter *filter,
                            can_receiver_callback_t callback, void *user_data);

/**
 * Removes a filter. Once this has returned, its callback is not running and will not
 * be called again, unless it is the callback that called it.
 *
 * @param id The ID of the filter. A negative one is ignored.
 */
void can_receiver_remove_filter(int id);

#ifdef __cplusplus
}
#endif

#endif /* CANBUS_CAN_RECEIVER_H_ */
