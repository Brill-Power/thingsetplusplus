/*
 * Copyright (c) 2026 Brill Power
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/* The kernel objects of the IP transport. To be used from user mode they must be globals,
 * outside the memory that user threads can access. */

#include <thingset++/internal/ip/ip_kernel_objects.h>

/* Server */

struct k_thread thingset_ip_accept_thread;
K_THREAD_STACK_DEFINE(thingset_ip_accept_stack, CONFIG_THINGSET_PLUS_PLUS_SOCKET_ACCEPT_THREAD_STACK_SIZE);
struct k_thread thingset_ip_handler_thread;
K_THREAD_STACK_DEFINE(thingset_ip_handler_stack, CONFIG_THINGSET_PLUS_PLUS_SOCKET_HANDLER_THREAD_STACK_SIZE);

/* Subscription */

struct k_thread thingset_ip_subscription_thread;
K_THREAD_STACK_DEFINE(thingset_ip_subscription_stack, THINGSET_IP_SUBSCRIPTION_THREAD_STACK_SIZE);
