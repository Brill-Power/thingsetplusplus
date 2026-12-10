/*
 * Copyright (c) 2026 Brill Power
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Runs in supervisor mode, even when the rest of ThingSet++ runs in user mode, so keep
 * it minimal. It checks that the thread exists, assigns it the resource pool, and grants
 * it access to the controller and to the kernel objects of the CAN transport and ISO-TP.
 */

#include <thingset++/internal/can/can_kernel_objects.h>
#include <thingset++/internal/can/isotp_fast_kernel_objects.h>
#include <thingset++/can/zephyr/thingset_can_access.h>
#include <zephyr/sys/util.h>

#ifdef CONFIG_USERSPACE
#include <zephyr/internal/syscall_handler.h>

/* True from k_thread_create() until the thread ends */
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
    /* k_thread_create() replaces the thread's resource pool with its creator's, so a
     * pool assigned before the thread exists would be silently lost. */
    if (!thread_exists(thread)) {
        return -ESRCH;
    }

    /* keep a pool that the application has already assigned */
    if (thread->resource_pool == NULL) {
        k_thread_heap_assign(thread, &thingset_can_resource_heap);
    }
#endif

    k_object_access_grant(can_dev, thread);

    k_object_access_grant(&can_sender_thread, thread);
    k_object_access_grant(can_sender_stack, thread);
    k_object_access_grant(&can_sender_start_lock, thread);
    k_object_access_grant(&can_sender_queue, thread);
    GRANT_EACH(can_sender_waiter_sems, thread);

    k_object_access_grant(&can_receiver_thread, thread);
    k_object_access_grant(can_receiver_stack, thread);
    k_object_access_grant(&can_receiver_lock, thread);
    GRANT_EACH(can_receiver_msgqs, thread);

    GRANT_EACH(can_listener_threads, thread);
    for (size_t i = 0; i < ARRAY_SIZE(can_listener_threads); i++) {
        k_object_access_grant(can_listener_stacks[i], thread);
    }
    GRANT_EACH(can_listener_msgqs, thread);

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

    k_object_access_grant(&thingset_can_bind_lock, thread);
    GRANT_EACH(thingset_can_response_sems, thread);

    return 0;
}
