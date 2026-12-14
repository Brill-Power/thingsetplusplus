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
 * Assigns the thread a resource pool and grants it access to the threads of the IP
 * transport and to the given sockets. thingset_ip_grant_access() calls it with the
 * sockets of a transport. Call it in supervisor mode.
 *
 * @retval 0 on success
 * @retval -ESRCH if the thread does not exist
 * @retval -EBADF if one of the sockets is not a socket
 */
int thingset_ip_grant_sockets(k_tid_t thread, const int *sockets, size_t count);

#ifdef __cplusplus
}
#endif

#endif /* THINGSET_IP_ACCESS_H_ */
