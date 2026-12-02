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
 * Starts one of the threads of a transport, in the mode of the caller.
 *
 * Started by a thread in supervisor mode, it is a thread in supervisor mode. Started by
 * a user thread, it is a user thread, in the memory domain of the caller and with
 * access to every kernel object that the caller has access to. Zephyr ends a user
 * thread that asks for a thread of a higher priority than its own, so that is refused
 * here first.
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
 * @retval -EPERM if the caller is a user thread of a lower priority than the one asked
 *         for.
 */
int thingset_thread_start(struct k_thread *thread, k_thread_stack_t *stack, size_t stack_size, k_thread_entry_t entry,
                          void *p1, int priority, const char *name);

/**
 * Whether the caller may start a thread of a priority: any, if it is in supervisor
 * mode; if it is a user thread, none higher than its own. For a transport that has to
 * know before it does what it could not undo. Says why not in the log.
 *
 * @param priority The priority of the thread.
 * @param name The name of the thread.
 */
bool thingset_thread_may_start(int priority, const char *name);

/**
 * For a thread of the transport whose k_poll() call has failed, to call before it looks
 * at its queues regardless.
 *
 * The kernel can only serve a user thread that waits on several queues at once from the
 * resource pool of the thread (see thingset_can_access.h). If there is none, or it is
 * full, the call fails at once. This reports it, once, and waits a moment, so that the
 * thread goes on doing its work, late, and does not keep every thread below it from
 * running.
 */
void thingset_thread_wait_without_poll(void);

#ifdef __cplusplus
}
#endif

#endif /* THINGSET_TRANSPORT_THREAD_H_ */
