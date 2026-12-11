/*
 * Copyright (c) 2026 Brill Power
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef THINGSET_IP_KERNEL_OBJECTS_H_
#define THINGSET_IP_KERNEL_OBJECTS_H_

/**
 * @file
 * The kernel objects of the IP transport: one server and one subscription at a time.
 */

#include <zephyr/kernel.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Server */

/** THINGSET_SERVER_MAX_CLIENTS, for C */
#define THINGSET_IP_SERVER_MAX_CLIENTS 8
/** sizeof(struct zsock_pollfd), without the header that declares it */
#define THINGSET_IP_POLL_ENTRY_SIZE 8

extern struct k_thread thingset_ip_accept_thread;
K_THREAD_STACK_DECLARE(thingset_ip_accept_stack, CONFIG_THINGSET_PLUS_PLUS_SOCKET_ACCEPT_THREAD_STACK_SIZE);
/** Requests are handled on its stack */
extern struct k_thread thingset_ip_handler_thread;
K_THREAD_STACK_DECLARE(thingset_ip_handler_stack, CONFIG_THINGSET_PLUS_PLUS_SOCKET_HANDLER_THREAD_STACK_SIZE);

/* Subscription */

#define THINGSET_IP_SUBSCRIPTION_THREAD_STACK_SIZE 1024
#define THINGSET_IP_SUBSCRIPTION_THREAD_PRIORITY   2

/** Reports are handed to the subscriber on its stack */
extern struct k_thread thingset_ip_subscription_thread;
K_THREAD_STACK_DECLARE(thingset_ip_subscription_stack, THINGSET_IP_SUBSCRIPTION_THREAD_STACK_SIZE);

#ifdef __cplusplus
}
#endif

#endif /* THINGSET_IP_KERNEL_OBJECTS_H_ */
