/*
 * Copyright (c) 2026 Brill Power
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "can_kernel_objects.h"
#include "../../zephyr/transport_thread.h"
#include <canbus/can_receiver.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/util.h>

LOG_MODULE_REGISTER(can_receiver, CONFIG_THINGSET_PLUS_PLUS_LOG_LEVEL);

/*
 * A filter. The driver puts the frames that pass it in the queue of the same index in
 * can_receiver_msgqs.
 */
struct can_receiver_slot
{
    atomic_t in_use;
    const struct device *dev;
    int driver_filter_id;
    can_receiver_callback_t callback;
    void *user_data;
};

static struct can_receiver_slot can_receiver_slots[CONFIG_THINGSET_PLUS_PLUS_CAN_RECEIVER_MAX_FILTERS];

static bool can_receiver_started;

static void can_receiver_main(void *p1, void *p2, void *p3)
{
    struct k_poll_event events[ARRAY_SIZE(can_receiver_slots)];

    ARG_UNUSED(p1);
    ARG_UNUSED(p2);
    ARG_UNUSED(p3);

    /* All the queues are waited on, in use or not: nothing arrives in a free one */
    for (size_t i = 0; i < ARRAY_SIZE(can_receiver_slots); i++) {
        k_poll_event_init(&events[i], K_POLL_TYPE_MSGQ_DATA_AVAILABLE, K_POLL_MODE_NOTIFY_ONLY,
                          &can_receiver_msgqs[i]);
    }

    while (true) {
        if (k_poll(events, ARRAY_SIZE(events), K_FOREVER) != 0) {
            thingset_thread_wait_without_poll();
        }

        for (size_t i = 0; i < ARRAY_SIZE(can_receiver_slots); i++) {
            struct can_receiver_slot *slot = &can_receiver_slots[i];
            struct can_frame frame;

            events[i].state = K_POLL_STATE_NOT_READY;

            while (k_msgq_get(&can_receiver_msgqs[i], &frame, K_NO_WAIT) == 0) {
                k_mutex_lock(&can_receiver_lock, K_FOREVER);
                if (atomic_get(&slot->in_use) && slot->callback != NULL) {
                    slot->callback(&frame, slot->user_data);
                }
                k_mutex_unlock(&can_receiver_lock);
            }
        }
    }
}

int can_receiver_add_filter(const struct device *dev, const struct can_filter *filter,
                            can_receiver_callback_t callback, void *user_data)
{
    int id = -ENOMEM;

    k_mutex_lock(&can_receiver_lock, K_FOREVER);

    if (!can_receiver_started) {
        int error = thingset_thread_start(&can_receiver_thread, can_receiver_stack,
                                     K_THREAD_STACK_SIZEOF(can_receiver_stack), can_receiver_main, NULL,
                                     K_PRIO_PREEMPT(CONFIG_THINGSET_PLUS_PLUS_CAN_RECEIVER_THREAD_PRIORITY),
                                     "can_receiver");
        if (error != 0) {
            k_mutex_unlock(&can_receiver_lock);
            return error;
        }
        can_receiver_started = true;
    }

    for (size_t i = 0; i < ARRAY_SIZE(can_receiver_slots); i++) {
        struct can_receiver_slot *slot = &can_receiver_slots[i];

        if (atomic_cas(&slot->in_use, 0, 1)) {
            k_msgq_purge(&can_receiver_msgqs[i]);
            slot->dev = dev;
            slot->callback = callback;
            slot->user_data = user_data;
            slot->driver_filter_id = can_add_rx_filter_msgq(dev, &can_receiver_msgqs[i], filter);
            if (slot->driver_filter_id < 0) {
                id = slot->driver_filter_id;
                atomic_clear(&slot->in_use);
            }
            else {
                id = (int)i;
            }
            break;
        }
    }

    k_mutex_unlock(&can_receiver_lock);

    if (id == -ENOMEM) {
        LOG_ERR("No filter left (see CONFIG_THINGSET_PLUS_PLUS_CAN_RECEIVER_MAX_FILTERS)");
    }
    return id;
}

void can_receiver_remove_filter(int id)
{
    if (id < 0 || id >= (int)ARRAY_SIZE(can_receiver_slots)) {
        return;
    }

    struct can_receiver_slot *slot = &can_receiver_slots[id];

    k_mutex_lock(&can_receiver_lock, K_FOREVER);
    if (atomic_get(&slot->in_use)) {
        can_remove_rx_filter(slot->dev, slot->driver_filter_id);
        k_msgq_purge(&can_receiver_msgqs[id]);
        slot->callback = NULL;
        atomic_clear(&slot->in_use);
    }
    k_mutex_unlock(&can_receiver_lock);
}
