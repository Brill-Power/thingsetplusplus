/*
 * Copyright (c) 2026 Brill Power
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef CANBUS_CAN_SENDER_H_
#define CANBUS_CAN_SENDER_H_

/**
 * @file
 * Sending of CAN frames by a thread of its own.
 *
 * can_send() either takes a callback, which runs in interrupt context and can
 * therefore not be registered by an unprivileged thread, or blocks until the frame
 * has been sent. The latter can take for ever: a frame that no other node
 * acknowledges is retransmitted without end. The sender thread is the one that
 * blocks, so that its users need not.
 *
 * Frames are sent one at a time, in the order in which they were handed over.
 */

#include <zephyr/drivers/can.h>
#include <zephyr/kernel.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Called when a frame handed over with @ref can_sender_submit has been dealt with.
 * Runs in the sender thread, and must not block it.
 *
 * @param error 0 if the frame was sent, otherwise the error from can_send().
 * @param user_data As passed to @ref can_sender_submit.
 */
typedef void (*can_sender_callback_t)(int error, void *user_data);

/**
 * Hands a frame over for sending and returns without waiting for it to be sent.
 *
 * @param dev The CAN device to send the frame on.
 * @param frame The frame, which is copied.
 * @param callback Called once the frame has been sent or has failed. May be NULL.
 * @param user_data Passed to the callback.
 *
 * @retval 0 if the frame was accepted. The callback will be called.
 * @retval -EAGAIN if too many frames are waiting already. The callback will not be
 *         called.
 * @retval -EPERM if the sender thread had yet to be started and the caller, a user
 *         thread, is of a lower priority than it. The callback will not be called.
 */
int can_sender_submit(const struct device *dev, const struct can_frame *frame,
                      can_sender_callback_t callback, void *user_data);

/**
 * Sends a frame and waits for it to have been sent, but no longer than the timeout.
 *
 * A frame that was not sent in time is not withdrawn: it stays in line, and goes out
 * if and when the bus allows it.
 *
 * @param dev The CAN device to send the frame on.
 * @param frame The frame, which is copied.
 * @param timeout How long to wait.
 *
 * @retval 0 if the frame was sent.
 * @retval -EAGAIN if it was not sent in time.
 * @retval -EBUSY if too many callers are waiting already, typically for frames that
 *         cannot be sent, or too many frames are waiting.
 * @retval -EPERM if the sender thread had yet to be started and the caller, a user
 *         thread, is of a lower priority than it.
 * @retval other The error from can_send().
 */
int can_sender_send(const struct device *dev, const struct can_frame *frame, k_timeout_t timeout);

#ifdef __cplusplus
}
#endif

#endif /* CANBUS_CAN_SENDER_H_ */
