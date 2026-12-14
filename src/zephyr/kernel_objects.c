/*
 * Copyright (c) 2026 Brill Power
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The resource pool that the transports share. It is built into the thingset++_kernel
 * library with their kernel objects, outside the memory that user threads can access.
 * This file runs in supervisor mode, even when the rest of ThingSet++ runs in user mode,
 * so put nothing else in it.
 */

#include <thingset++/internal/zephyr/kernel_objects.h>
#include <zephyr/sys/util.h>
#ifdef CONFIG_THINGSET_PLUS_PLUS_BACKEND_SOCKET
#include <thingset++/internal/ip/ip_kernel_objects.h>
#endif

#ifdef CONFIG_USERSPACE
#include <zephyr/internal/syscall_handler.h>

/* Heap space that the kernel's copy of 'bytes' bytes takes: the copy, the pointer to the
 * heap that the kernel stores in front of it, and the heap's header for the block
 * (8 bytes at most), in the heap's units of 8 bytes. */
#define COPY_SIZE(bytes) (ROUND_UP((bytes) + sizeof(void *), 8) + 8)

/* When a user thread calls k_poll(), the kernel copies the events into memory from the
 * thread's resource pool until the call returns. The CAN receiver thread and the ISO-TP
 * thread each call k_poll() on all their queues, one call at a time. */
#ifdef CONFIG_THINGSET_PLUS_PLUS_BACKEND_CAN
#define CAN_SIZE                                                                                                       \
    (COPY_SIZE(CONFIG_THINGSET_PLUS_PLUS_CAN_RECEIVER_MAX_FILTERS * sizeof(struct k_poll_event))                       \
     + COPY_SIZE((CONFIG_ISOTP_FAST_MAX_BINDINGS + 1) * sizeof(struct k_poll_event)))
#else
#define CAN_SIZE 0
#endif

/* When a user thread calls poll(), the kernel copies the list of sockets into the pool:
 * one socket per client for the server's handler thread, and one each for the accept
 * thread and a subscription's thread. setsockopt() copies the option value, an int, when
 * listen() sets up keep-alive. */
#ifdef CONFIG_THINGSET_PLUS_PLUS_BACKEND_SOCKET
#define IP_SIZE                                                                                                        \
    (COPY_SIZE(THINGSET_IP_SERVER_MAX_CLIENTS * THINGSET_IP_POLL_ENTRY_SIZE)                                           \
     + 2 * COPY_SIZE(THINGSET_IP_POLL_ENTRY_SIZE) + COPY_SIZE(sizeof(int)))
#else
#define IP_SIZE 0
#endif

/* The heap's own bookkeeping: a header of 16 bytes (40 with CONFIG_SYS_HEAP_RUNTIME_STATS
 * on a 64-bit CPU), 4 bytes for each free list, of which a heap of up to 2 KB has 8 at
 * most, and up to 16 bytes for the end marker and alignment. That is 88 bytes at most. */
#define RESOURCE_HEAP_OVERHEAD 96

/* Has room for one call at a time by each of the transports' threads */
K_HEAP_DEFINE(thingset_resource_heap, CAN_SIZE + IP_SIZE + RESOURCE_HEAP_OVERHEAD);

/* True from k_thread_create() until the thread ends */
static bool thread_exists(k_tid_t thread)
{
    struct k_object *object = k_object_find(thread);

    return object != NULL && (object->flags & K_OBJ_FLAG_INITIALIZED) != 0;
}
#endif /* CONFIG_USERSPACE */

int thingset_thread_provide_resource_pool(k_tid_t thread)
{
#ifdef CONFIG_USERSPACE
    /* k_thread_create() replaces the thread's resource pool with its creator's, so a
     * pool assigned before the thread exists would be silently lost. */
    if (!thread_exists(thread)) {
        return -ESRCH;
    }

    /* keep a pool that the application has already assigned */
    if (thread->resource_pool == NULL) {
        k_thread_heap_assign(thread, &thingset_resource_heap);
    }
#else
    ARG_UNUSED(thread);
#endif
    return 0;
}
