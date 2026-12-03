/*
 * Copyright (c) 2026 Brill Power
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef THINGSET_TRANSPORT_THREAD_H_
#define THINGSET_TRANSPORT_THREAD_H_

#include <zephyr/kernel.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Starts a thread of a transport in the mode of the caller. Started by a user thread,
 * it inherits the caller's memory domain and access to kernel objects.
 *
 * @retval 0 if the thread was started
 * @retval -EPERM if the caller is a user thread of lower priority than the one asked
 *         for, which Zephyr would end it for
 */
int thingset_thread_start(struct k_thread *thread, k_thread_stack_t *stack, size_t stack_size, k_thread_entry_t entry,
                          void *p1, int priority, const char *name);

/**
 * Whether the caller may start a thread of this priority: a user thread, none higher
 * than its own. Logs why not.
 */
bool thingset_thread_may_start(int priority, const char *name);

/**
 * For a thread whose k_poll() has failed, which it does at once for a user thread whose
 * resource pool is missing or full. Logs it once and sleeps a moment, so that the thread
 * keeps working without starving those below it.
 */
void thingset_thread_wait_without_poll(void);

#ifdef __cplusplus
}
#endif

#endif /* THINGSET_TRANSPORT_THREAD_H_ */
