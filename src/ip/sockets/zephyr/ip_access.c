/*
 * Copyright (c) 2026 Brill Power
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * This runs in supervisor mode in an application whose other ThingSet++ code does not.
 * It is to remain what it is: the provision of a resource pool, which fails if the
 * thread does not exist, and a list of k_object_access_grant() calls for the objects
 * of ip_kernel_objects.c and for the sockets it is given. Nothing else.
 */

/* Zephyr's network headers are not written to the warning set of the library */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wtype-limits"
#pragma GCC diagnostic ignored "-Wshadow"
#include <zephyr/net/socket.h>
#pragma GCC diagnostic pop

#include <thingset++/internal/zephyr/kernel_objects.h>
#include <thingset++/internal/ip/ip_access.h>
#include <thingset++/internal/ip/ip_kernel_objects.h>

int thingset_ip_grant_sockets(k_tid_t thread, const int *sockets, size_t count)
{
    int result = thingset_thread_provide_resource_pool(thread);
    if (result != 0) {
        return result;
    }

    /* Server */
    k_object_access_grant(&thingset_ip_accept_thread, thread);
    k_object_access_grant(thingset_ip_accept_stack, thread);
    k_object_access_grant(&thingset_ip_handler_thread, thread);
    k_object_access_grant(thingset_ip_handler_stack, thread);

    /* Subscription */
    k_object_access_grant(&thingset_ip_subscription_thread, thread);
    k_object_access_grant(thingset_ip_subscription_stack, thread);

    /* A socket is a kernel object of the network stack's, which names it */
    for (size_t i = 0; i < count; i++) {
        void *socket = zsock_get_context_object(sockets[i]);
        if (socket == NULL) {
            return -EBADF;
        }
        k_object_access_grant(socket, thread);
    }

    return 0;
}
