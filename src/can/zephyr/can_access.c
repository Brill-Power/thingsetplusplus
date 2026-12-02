/*
 * Copyright (c) 2026 Brill Power
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * This runs in supervisor mode in an application whose other ThingSet++ code does not.
 * It is to remain what it is: a check that the thread exists, a list of
 * k_object_access_grant() calls for the objects of can_kernel_objects.c and for the
 * controller it is given, and the assignment of the resource pool. Nothing else.
 */

#include "can_kernel_objects.h"
#include <thingset++/can/zephyr/thingset_can_access.h>
#include <zephyr/sys/util.h>

#ifdef CONFIG_USERSPACE
#include <zephyr/internal/syscall_handler.h>

/* Whether the kernel has set the thread up, and the thread has not ended since */
static bool thread_exists(k_tid_t thread)
{
    struct k_object *object = k_object_find(thread);

    return object != NULL && (object->flags & K_OBJ_FLAG_INITIALIZED) != 0;
}
#endif

#define GRANT_EACH(objects, thread)                                                                                    \
    for (size_t i = 0; i < ARRAY_SIZE(objects); i++) {                                                                 \
        k_object_access_grant(&(objects)[i], thread);                                                                  \
    }

int thingset_can_grant_access(const struct device *can_dev, k_tid_t thread)
{
#ifdef CONFIG_USERSPACE
    /* The kernel gives a thread the resource pool of its creator when it sets the thread
     * up, whatever the thread was assigned before: that would be lost without a trace. */
    if (!thread_exists(thread)) {
        return -ESRCH;
    }

    /* a pool that the application has assigned for uses of its own is left in place */
    if (thread->resource_pool == NULL) {
        k_thread_heap_assign(thread, &thingset_can_resource_heap);
    }
#endif

    k_object_access_grant(can_dev, thread);

    /* CAN sender */
    k_object_access_grant(&can_sender_thread, thread);
    k_object_access_grant(can_sender_stack, thread);
    k_object_access_grant(&can_sender_start_lock, thread);
    k_object_access_grant(&can_sender_queue, thread);
    GRANT_EACH(can_sender_waiter_sems, thread);

    /* CAN receiver */
    k_object_access_grant(&can_receiver_thread, thread);
    k_object_access_grant(can_receiver_stack, thread);
    k_object_access_grant(&can_receiver_lock, thread);
    GRANT_EACH(can_receiver_msgqs, thread);

    /* CAN listeners (subscriptions) */
    GRANT_EACH(can_listener_threads, thread);
    for (size_t i = 0; i < ARRAY_SIZE(can_listener_threads); i++) {
        k_object_access_grant(can_listener_stacks[i], thread);
    }
    GRANT_EACH(can_listener_msgqs, thread);

    /* ISO-TP */
    k_object_access_grant(&isotp_fast_thread, thread);
    k_object_access_grant(isotp_fast_thread_stack, thread);
    k_object_access_grant(&isotp_fast_send_lists_lock, thread);
    k_object_access_grant(&isotp_fast_recv_lists_lock, thread);
    k_object_access_grant(&isotp_fast_work_sem, thread);
    k_object_access_grant(&isotp_fast_work_lock, thread);
    k_object_access_grant(&isotp_fast_rx_queues_lock, thread);
    GRANT_EACH(isotp_fast_rx_msgqs, thread);
#if defined(CONFIG_ISOTP_FAST_PER_FRAME_DISPATCH) || defined(CONFIG_ISOTP_FAST_BLOCKING_RECEIVE)
    GRANT_EACH(isotp_fast_recv_msgqs, thread);
#endif
#ifdef CONFIG_ISOTP_FAST_BLOCKING_RECEIVE
    GRANT_EACH(isotp_fast_await_sems, thread);
#endif

    /* ThingSet over CAN */
    k_object_access_grant(&thingset_can_bind_lock, thread);
    GRANT_EACH(thingset_can_response_sems, thread);

    return 0;
}
