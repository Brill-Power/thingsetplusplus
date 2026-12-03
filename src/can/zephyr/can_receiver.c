/*
 * Copyright (c) 2026 Brill Power
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <canbus/can_receiver.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/util.h>

LOG_MODULE_REGISTER(can_receiver, CONFIG_THINGSET_PLUS_PLUS_LOG_LEVEL);

/*
 * A filter and the queue that the driver puts its frames in. A fixed number of them,
 * defined here: kernel objects have to be known to the build to be of use to an
 * unprivileged thread, which those inside an object of the caller's are not.
 */
struct can_receiver_slot
{
    struct k_msgq msgq;
    struct can_frame frames[CONFIG_THINGSET_PLUS_PLUS_CAN_RECEIVER_QUEUE_DEPTH];
    atomic_t in_use;
    const struct device *dev;
    int driver_filter_id;
    can_receiver_callback_t callback;
    void *user_data;
};

static struct can_receiver_slot can_receiver_slots[CONFIG_THINGSET_PLUS_PLUS_CAN_RECEIVER_MAX_FILTERS];

/* the queues are set up at build time: an unprivileged thread cannot set one up */
#define CAN_RECEIVER_SLOT_INIT(i, _)                                                                \
    {                                                                                               \
        .msgq = Z_MSGQ_INITIALIZER(can_receiver_slots[i].msgq, (char *)can_receiver_slots[i].frames, \
                                   sizeof(struct can_frame),                                        \
                                   CONFIG_THINGSET_PLUS_PLUS_CAN_RECEIVER_QUEUE_DEPTH),             \
    }

static struct can_receiver_slot can_receiver_slots[] = {
    LISTIFY(CONFIG_THINGSET_PLUS_PLUS_CAN_RECEIVER_MAX_FILTERS, CAN_RECEIVER_SLOT_INIT, (, ))
};

/* Held while a callback runs, and while a filter is added or removed */
static K_MUTEX_DEFINE(can_receiver_lock);

static K_THREAD_STACK_DEFINE(can_receiver_stack, CONFIG_THINGSET_PLUS_PLUS_CAN_RECEIVER_THREAD_STACK_SIZE);
static struct k_thread can_receiver_thread;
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
                          &can_receiver_slots[i].msgq);
    }

    while (true) {
        k_poll(events, ARRAY_SIZE(events), K_FOREVER);

        for (size_t i = 0; i < ARRAY_SIZE(can_receiver_slots); i++) {
            struct can_receiver_slot *slot = &can_receiver_slots[i];
            struct can_frame frame;

            events[i].state = K_POLL_STATE_NOT_READY;

            while (k_msgq_get(&slot->msgq, &frame, K_NO_WAIT) == 0) {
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
        k_thread_create(&can_receiver_thread, can_receiver_stack,
                        K_THREAD_STACK_SIZEOF(can_receiver_stack), can_receiver_main, NULL, NULL, NULL,
                        K_PRIO_PREEMPT(CONFIG_THINGSET_PLUS_PLUS_CAN_RECEIVER_THREAD_PRIORITY), 0,
                        K_NO_WAIT);
        k_thread_name_set(&can_receiver_thread, "can_receiver");
        can_receiver_started = true;
    }

    for (size_t i = 0; i < ARRAY_SIZE(can_receiver_slots); i++) {
        struct can_receiver_slot *slot = &can_receiver_slots[i];

        if (atomic_cas(&slot->in_use, 0, 1)) {
            k_msgq_purge(&slot->msgq);
            slot->dev = dev;
            slot->callback = callback;
            slot->user_data = user_data;
            slot->driver_filter_id = can_add_rx_filter_msgq(dev, &slot->msgq, filter);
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
        k_msgq_purge(&slot->msgq);
        slot->callback = NULL;
        atomic_clear(&slot->in_use);
    }
    k_mutex_unlock(&can_receiver_lock);
}
