/*
 * Copyright (c) 2026 Brill Power
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The kernel objects of ISO-TP. See can_kernel_objects.c for why they are in a file of
 * their own. Put only kernel objects and their buffers in this file.
 */

#include <thingset++/internal/can/isotp_fast_kernel_objects.h>
#include <thingset++/internal/can/kernel_object_arrays.h>

struct k_thread isotp_fast_thread;
K_THREAD_STACK_DEFINE(isotp_fast_thread_stack, CONFIG_ISOTP_FAST_THREAD_STACK_SIZE);
K_MUTEX_DEFINE(isotp_fast_send_lists_lock);
K_MUTEX_DEFINE(isotp_fast_recv_lists_lock);
K_SEM_DEFINE(isotp_fast_work_sem, 0, 1);
K_MUTEX_DEFINE(isotp_fast_work_lock);
K_MUTEX_DEFINE(isotp_fast_rx_queues_lock);
MSGQ_ARRAY_DEFINE(isotp_fast_rx_msgqs, CONFIG_ISOTP_FAST_MAX_BINDINGS, struct can_frame,
                  CONFIG_ISOTP_FAST_RX_QUEUE_DEPTH);

#if defined(CONFIG_ISOTP_FAST_PER_FRAME_DISPATCH) || defined(CONFIG_ISOTP_FAST_BLOCKING_RECEIVE)
MSGQ_ARRAY_DEFINE(isotp_fast_recv_msgqs, CONFIG_ISOTP_FAST_RX_BUF_COUNT, struct net_buf *,
                  CONFIG_ISOTP_FAST_RX_MAX_PACKET_COUNT);
#endif

#ifdef CONFIG_ISOTP_FAST_BLOCKING_RECEIVE
SEM_ARRAY_DEFINE(isotp_fast_await_sems, CONFIG_ISOTP_FAST_RX_BUF_COUNT);
#endif
