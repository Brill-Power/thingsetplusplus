/*
 * Copyright (c) 2026 Brill Power
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <thingset++/internal/can/can_thread.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(can_thread, CONFIG_THINGSET_PLUS_PLUS_LOG_LEVEL);

/* How long a thread sleeps between checks of its queues when k_poll() fails */
#define WITHOUT_POLL_INTERVAL K_MSEC(1)

int can_thread_start(struct k_thread *thread, k_thread_stack_t *stack, size_t stack_size, k_thread_entry_t entry,
                     void *p1, int priority, const char *name)
{
    uint32_t options = 0;

    if (k_is_user_context()) {
        int own_priority = k_thread_priority_get(k_current_get());

        /* Zephyr ends a user thread that asks k_thread_create() for a priority higher
         * than its own (a lower number), so refuse that here. */
        if (own_priority > priority) {
            LOG_ERR("Thread %s (priority %d) cannot be started by a user thread of priority %d", name, priority,
                    own_priority);
            return -EPERM;
        }
        options = K_USER | K_INHERIT_PERMS;
    }

    k_thread_create(thread, stack, stack_size, entry, p1, NULL, NULL, priority, options, K_NO_WAIT);
    k_thread_name_set(thread, name);
    return 0;
}

void can_thread_wait_without_poll(void)
{
    static bool reported;

    if (!reported) {
        reported = true;
        LOG_ERR("A thread of the CAN transport cannot wait for its queues: it has no resource pool, "
                "or the pool is full (see thingset_can_access.h)");
    }
    k_sleep(WITHOUT_POLL_INTERVAL);
}
