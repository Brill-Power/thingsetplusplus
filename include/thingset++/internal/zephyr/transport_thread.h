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
 * Starts one of a transport's threads in the same mode as the caller: supervisor or
 * user. A user thread inherits the caller's memory domain and its access to kernel
 * objects.
 *
 * @param thread The thread, which must not be running.
 * @param stack Its stack.
 * @param stack_size The size of the stack, as K_THREAD_STACK_SIZEOF() gives it.
 * @param entry What the thread runs.
 * @param p1 Passed to the entry function.
 * @param priority The priority of the thread.
 * @param name The name of the thread.
 *
 * @retval 0 if the thread was started.
 * @retval -EPERM if the caller is a user thread of lower priority than @p priority
 */
int thingset_thread_start(struct k_thread *thread, k_thread_stack_t *stack, size_t stack_size, k_thread_entry_t entry,
                          void *p1, int priority, const char *name);

/**
 * Whether the caller may start a thread of this priority. A thread in supervisor mode
 * may start any; a user thread may start none of higher priority than its own. Logs the
 * reason if not. For a transport that must know before it does something that it cannot
 * undo.
 */
bool thingset_thread_may_start(int priority, const char *name);

/**
 * Call this when k_poll() fails in one of a transport's threads, then check the queues
 * anyway.
 *
 * In a user thread k_poll() fails immediately if the thread's resource pool is missing
 * or full (see thingset_can_access.h). This logs the failure once and sleeps briefly, so
 * that the thread keeps working without starving lower-priority threads.
 */
void thingset_thread_wait_without_poll(void);

#ifdef __cplusplus
}
#endif

#endif /* THINGSET_TRANSPORT_THREAD_H_ */
