/*
 * Copyright (c) 2026 Brill Power
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The resource pool of the transports.
 *
 * Some threads of the transports wait on several things at once: the CAN receiver
 * thread and the ISO-TP thread on several queues, with k_poll(), and the threads of the
 * IP transport on sockets, with poll(). For a user thread the kernel works on a copy of
 * what is waited on, which it takes from the resource pool of the thread for as long as
 * the call lasts. This is that pool. It has room for one such call by each of the
 * threads, which is all that is ever asked of it: none of them makes a second call
 * before its first has returned.
 *
 * Like the kernel objects of the transports, it is in the thingset++_kernel library,
 * out of the reach of user threads. This runs in supervisor mode in an application whose
 * other ThingSet++ code does not: nothing else belongs in this file.
 */

#include "kernel_objects.h"
#include <zephyr/sys/util.h>
#ifdef CONFIG_THINGSET_PLUS_PLUS_BACKEND_SOCKET
#include "../ip/sockets/zephyr/ip_kernel_objects.h"
#endif

#ifdef CONFIG_USERSPACE
#include <zephyr/internal/syscall_handler.h>

/* A copy of so many bytes, the reference to the pool that the kernel keeps with it, and
 * what the heap needs to keep track of a block */
#define COPY_SIZE(bytes) (ROUND_UP((bytes) + sizeof(void *), 8) + 8)

#ifdef CONFIG_THINGSET_PLUS_PLUS_BACKEND_CAN
#define CAN_SIZE                                                                                                       \
    (COPY_SIZE(CONFIG_THINGSET_PLUS_PLUS_CAN_RECEIVER_MAX_FILTERS * sizeof(struct k_poll_event))                       \
     + COPY_SIZE((CONFIG_ISOTP_FAST_MAX_BINDINGS + 1) * sizeof(struct k_poll_event)))
#else
#define CAN_SIZE 0
#endif

/* The handler thread of a server waits on the sockets of all its clients, and the accept
 * thread and the thread of a subscription on a socket each, with poll(): the kernel
 * works on a copy of the sockets that are waited on. It does the same with the value of
 * an option that is set on a socket, which is an integer when a server is told to
 * listen. While the handler thread waits for the rest of a request, on the socket of
 * that one client, it does not wait on all of them: that takes no more. */
#ifdef CONFIG_THINGSET_PLUS_PLUS_BACKEND_SOCKET
#define IP_SIZE                                                                                                        \
    (COPY_SIZE(THINGSET_IP_SERVER_MAX_CLIENTS * THINGSET_IP_POLL_ENTRY_SIZE)                                           \
     + 2 * COPY_SIZE(THINGSET_IP_POLL_ENTRY_SIZE) + COPY_SIZE(sizeof(int)))
#else
#define IP_SIZE 0
#endif

/* What the heap needs for itself, with a little to spare */
#define RESOURCE_HEAP_OVERHEAD 96

K_HEAP_DEFINE(thingset_resource_heap, CAN_SIZE + IP_SIZE + RESOURCE_HEAP_OVERHEAD);

/* Whether the kernel has set the thread up, and the thread has not ended since */
static bool thread_exists(k_tid_t thread)
{
    struct k_object *object = k_object_find(thread);

    return object != NULL && (object->flags & K_OBJ_FLAG_INITIALIZED) != 0;
}
#endif /* CONFIG_USERSPACE */

int thingset_thread_provide_resource_pool(k_tid_t thread)
{
#ifdef CONFIG_USERSPACE
    if (!thread_exists(thread)) {
        return -ESRCH;
    }

    /* a pool that the application has assigned for uses of its own is left in place */
    if (thread->resource_pool == NULL) {
        k_thread_heap_assign(thread, &thingset_resource_heap);
    }
#else
    ARG_UNUSED(thread);
#endif
    return 0;
}
