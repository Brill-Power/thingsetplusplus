/*
 * Copyright (c) 2026 Brill Power
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <canbus/can_listener.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/util.h>

LOG_MODULE_REGISTER(can_listener, CONFIG_THINGSET_PLUS_PLUS_LOG_LEVEL);

struct can_listener_slot
{
    struct k_msgq msgq;
    struct can_frame frames[CONFIG_THINGSET_PLUS_PLUS_CAN_SUBSCRIPTION_QUEUE_DEPTH];
    struct k_thread thread;
    atomic_t in_use;
    const struct device *dev;
    int driver_filter_id;
    can_listener_entry_t entry;
    void *user_data;
};

static struct can_listener_slot can_listener_slots[CONFIG_THINGSET_PLUS_PLUS_CAN_MAX_SUBSCRIPTIONS];

/* the queues are set up at build time: an unprivileged thread cannot set one up */
#define CAN_LISTENER_SLOT_INIT(i, _)                                                                \
    {                                                                                               \
        .msgq = Z_MSGQ_INITIALIZER(can_listener_slots[i].msgq, (char *)can_listener_slots[i].frames, \
                                   sizeof(struct can_frame),                                        \
                                   CONFIG_THINGSET_PLUS_PLUS_CAN_SUBSCRIPTION_QUEUE_DEPTH),         \
    }

static struct can_listener_slot can_listener_slots[] = {
    LISTIFY(CONFIG_THINGSET_PLUS_PLUS_CAN_MAX_SUBSCRIPTIONS, CAN_LISTENER_SLOT_INIT, (, ))
};

static K_THREAD_STACK_ARRAY_DEFINE(can_listener_stacks, CONFIG_THINGSET_PLUS_PLUS_CAN_MAX_SUBSCRIPTIONS,
                                   CONFIG_THINGSET_PLUS_PLUS_CAN_SUBSCRIPTION_THREAD_STACK_SIZE);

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

        k_msgq_purge(&slot->msgq);
        slot->dev = dev;
        slot->entry = entry;
        slot->user_data = user_data;
        slot->driver_filter_id = can_add_rx_filter_msgq(dev, &slot->msgq, filter);
        if (slot->driver_filter_id < 0) {
            int error = slot->driver_filter_id;

            atomic_clear(&slot->in_use);
            return error;
        }

        k_thread_create(&slot->thread, can_listener_stacks[i],
                        K_THREAD_STACK_SIZEOF(can_listener_stacks[i]), can_listener_main, slot, NULL,
                        NULL, CONFIG_THINGSET_PLUS_PLUS_CAN_SUBSCRIPTION_THREAD_PRIORITY, 0, K_NO_WAIT);
        k_thread_name_set(&slot->thread, "can_listener");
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
    return k_msgq_get(&can_listener_slots[id].msgq, frame, timeout);
}

void can_listener_stop(int id)
{
    if (id < 0 || id >= (int)ARRAY_SIZE(can_listener_slots)) {
        return;
    }

    struct can_listener_slot *slot = &can_listener_slots[id];

    if (atomic_get(&slot->in_use)) {
        can_remove_rx_filter(slot->dev, slot->driver_filter_id);
        k_thread_abort(&slot->thread);
        k_msgq_purge(&slot->msgq);
        atomic_clear(&slot->in_use);
    }
}
