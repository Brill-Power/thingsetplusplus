/*
 * Copyright (c) 2026 Brill Power
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <thingset++/internal/can/can_kernel_objects.h>
#include <thingset++/internal/zephyr/transport_thread.h>
#include <canbus/can_listener.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/util.h>

LOG_MODULE_REGISTER(can_listener, CONFIG_THINGSET_PLUS_PLUS_LOG_LEVEL);

/* Its thread, stack and queue are those of the same index in can_kernel_objects.c */
struct can_listener_slot
{
    atomic_t in_use;
    atomic_t stopping;
    const struct device *dev;
    int driver_filter_id;
    can_listener_entry_t entry;
    void *user_data;
};

static struct can_listener_slot can_listener_slots[CONFIG_THINGSET_PLUS_PLUS_CAN_MAX_SUBSCRIPTIONS];

static void can_listener_main(void *p1, void *p2, void *p3)
{
    struct can_listener_slot *slot = p1;

    ARG_UNUSED(p2);
    ARG_UNUSED(p3);

    slot->entry((int)(slot - can_listener_slots), slot->user_data);
}

int can_listener_start(const struct device *dev, const struct can_filter *filter,
                       can_listener_entry_t entry, void *user_data)
{
    for (size_t i = 0; i < ARRAY_SIZE(can_listener_slots); i++) {
        struct can_listener_slot *slot = &can_listener_slots[i];

        if (!atomic_cas(&slot->in_use, 0, 1)) {
            continue;
        }

        k_msgq_purge(&can_listener_msgqs[i]);
        atomic_clear(&slot->stopping);
        slot->dev = dev;
        slot->entry = entry;
        slot->user_data = user_data;
        slot->driver_filter_id = can_add_rx_filter_msgq(dev, &can_listener_msgqs[i], filter);
        if (slot->driver_filter_id < 0) {
            int error = slot->driver_filter_id;

            atomic_clear(&slot->in_use);
            return error;
        }

        int error = thingset_thread_start(&can_listener_threads[i], can_listener_stacks[i],
                                     K_THREAD_STACK_SIZEOF(can_listener_stacks[i]), can_listener_main, slot,
                                     CONFIG_THINGSET_PLUS_PLUS_CAN_SUBSCRIPTION_THREAD_PRIORITY,
                                     "can_listener");
        if (error != 0) {
            can_remove_rx_filter(slot->dev, slot->driver_filter_id);
            atomic_clear(&slot->in_use);
            return error;
        }
        return (int)i;
    }

    LOG_ERR("No listener left (see CONFIG_THINGSET_PLUS_PLUS_CAN_MAX_SUBSCRIPTIONS)");
    return -ENOMEM;
}

int can_listener_receive(int id, struct can_frame *frame, k_timeout_t timeout)
{
    if (id < 0 || id >= (int)ARRAY_SIZE(can_listener_slots)) {
        return -EINVAL;
    }

    struct can_listener_slot *slot = &can_listener_slots[id];

    if (atomic_get(&slot->stopping)) {
        return -ECANCELED;
    }
    int result = k_msgq_get(&can_listener_msgqs[id], frame, timeout);
    /* can_listener_stop() wakes the thread with an empty frame, so check again. */
    if (atomic_get(&slot->stopping)) {
        return -ECANCELED;
    }
    return result;
}

void can_listener_stop(int id)
{
    if (id < 0 || id >= (int)ARRAY_SIZE(can_listener_slots)) {
        return;
    }

    struct can_listener_slot *slot = &can_listener_slots[id];

    if (!atomic_get(&slot->in_use)) {
        return;
    }

    can_remove_rx_filter(slot->dev, slot->driver_filter_id);

    if (k_current_get() == &can_listener_threads[id]) {
        /* The thread is stopping itself, so nothing can wait for it to return. It ends
         * here and its listener stays in use. */
        k_thread_abort(k_current_get());
        return;
    }

    /* Aborting the thread could leave a lock held or memory allocated. Instead, ask it
     * to return, wake it and wait for it to end. */
    static const struct can_frame wake_up;

    atomic_set(&slot->stopping, 1);
    (void)k_msgq_put(&can_listener_msgqs[id], &wake_up, K_NO_WAIT);
    k_thread_join(&can_listener_threads[id], K_FOREVER);

    k_msgq_purge(&can_listener_msgqs[id]);
    atomic_clear(&slot->in_use);
}
