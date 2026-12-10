/*
 * Copyright (c) 2026 Brill Power
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef ISOTP_FAST_KERNEL_OBJECTS_H_
#define ISOTP_FAST_KERNEL_OBJECTS_H_

/**
 * @file
 * @brief The kernel objects of ISO-TP
 *
 * Defined in isotp_fast_kernel_objects.c. See can_kernel_objects.c for why they are not
 * in isotp_fast.c.
 */

#include <zephyr/drivers/can.h>
#include <zephyr/kernel.h>

#ifdef __cplusplus
extern "C" {
#endif

/* forward declared: the header's name differs between Zephyr releases */
struct net_buf;

extern struct k_thread isotp_fast_thread;
K_THREAD_STACK_DECLARE(isotp_fast_thread_stack, CONFIG_ISOTP_FAST_THREAD_STACK_SIZE);
/**
 * Guards isotp_send_ctx_list of every bound context. The ISO-TP thread and the callers of
 * isotp_fast_send() both change them. Never held while a callback runs.
 */
extern struct k_mutex isotp_fast_send_lists_lock;
/** Guards isotp_recv_ctx_list of every bound context. Never held while a callback runs. */
extern struct k_mutex isotp_fast_recv_lists_lock;
/** Given when the state machine of a context is due to run */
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
/** Callers of isotp_fast_recv() wait on these for a message to start; one per receive context */
extern struct k_sem isotp_fast_await_sems[CONFIG_ISOTP_FAST_RX_BUF_COUNT];
#endif

#ifdef __cplusplus
}
#endif

#endif /* ISOTP_FAST_KERNEL_OBJECTS_H_ */
