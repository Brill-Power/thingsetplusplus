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

/** Runs in the receiver thread, which all filters share: must not block. */
typedef void (*can_receiver_callback_t)(const struct can_frame *frame, void *user_data);

/**
 * Has the frames that pass a filter handed to a callback.
 *
 * @retval the non-negative ID of the filter
 * @retval -ENOMEM if all filters are in use
 * @retval -EPERM if the caller is a user thread of lower priority than the receiver's
 * @retval other The error from can_add_rx_filter_msgq()
 */
int can_receiver_add_filter(const struct device *dev, const struct can_filter *filter,
                            can_receiver_callback_t callback, void *user_data);

/**
 * Removes a filter. On return its callback is not running and will not be called
 * again, unless it is the callback that called this. A negative ID is ignored.
 */
void can_receiver_remove_filter(int id);

#ifdef __cplusplus
}
#endif

#endif /* CANBUS_CAN_RECEIVER_H_ */
