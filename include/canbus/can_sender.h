/*
 * Copyright (c) 2026 Brill Power
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef CANBUS_CAN_SENDER_H_
#define CANBUS_CAN_SENDER_H_

/**
 * @file
 * Sends CAN frames from a thread, in the order submitted. A user thread cannot
 * register a can_send() callback, and a blocking can_send() may never return: an
 * unacknowledged frame is retransmitted without end.
 */

#include <zephyr/drivers/can.h>
#include <zephyr/kernel.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Runs in the sender thread: must not block.
 *
 * @param error 0 if the frame was sent, otherwise the error from can_send().
 */
typedef void (*can_sender_callback_t)(int error, void *user_data);

/**
 * Queues a frame for sending. The callback, which may be NULL, is called only if 0 is
 * returned.
 *
 * @retval 0 if the frame was queued
 * @retval -EAGAIN if the queue is full
 * @retval -EPERM if the caller is a user thread of lower priority than the sender's
 */
int can_sender_submit(const struct device *dev, const struct can_frame *frame,
                      can_sender_callback_t callback, void *user_data);

/**
 * Sends a frame and waits for it to be sent. A frame not sent in time stays queued.
 *
 * @retval 0 if the frame was sent
 * @retval -EAGAIN if it was not sent in time
 * @retval -EBUSY if too many callers or frames are waiting
 * @retval -EPERM if the caller is a user thread of lower priority than the sender's
 * @return otherwise the negative error code from can_send(), such as -ENETDOWN
 */
int can_sender_send(const struct device *dev, const struct can_frame *frame, k_timeout_t timeout);

#ifdef __cplusplus
}
#endif

#endif /* CANBUS_CAN_SENDER_H_ */
