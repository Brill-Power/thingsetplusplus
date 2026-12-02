/*
 * Copyright (c) 2026 Brill Power
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef THINGSET_IP_ACCESS_H_
#define THINGSET_IP_ACCESS_H_

#include <zephyr/kernel.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Gives a thread a resource pool, and access to the kernel objects of the IP transport
 * and to the sockets of one of its transports. What thingset_ip_grant_access() is made
 * of: see thingset_ip_access.hpp. To be called in supervisor mode.
 *
 * @param thread The thread.
 * @param sockets The sockets of the transport.
 * @param count How many there are.
 *
 * @retval 0 on success.
 * @retval -ESRCH if the thread does not exist. Nothing has been done.
 * @retval -EBADF if one of the sockets is not a socket.
 */
int thingset_ip_grant_sockets(k_tid_t thread, const int *sockets, size_t count);

#ifdef __cplusplus
}
#endif

#endif /* THINGSET_IP_ACCESS_H_ */
