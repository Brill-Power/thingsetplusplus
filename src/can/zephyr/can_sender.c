/*
 * Copyright (c) 2026 Brill Power
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <canbus/can_sender.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/atomic.h>

LOG_MODULE_REGISTER(can_sender, CONFIG_THINGSET_PLUS_PLUS_LOG_LEVEL);

struct can_sender_item
{
    const struct device *dev;
    can_sender_callback_t callback;
    void *user_data;
    struct can_frame frame;
};

K_MSGQ_DEFINE(can_sender_queue, sizeof(struct can_sender_item),
              CONFIG_THINGSET_PLUS_PLUS_CAN_SENDER_QUEUE_DEPTH, 4);

static K_THREAD_STACK_DEFINE(can_sender_stack, CONFIG_THINGSET_PLUS_PLUS_CAN_SENDER_THREAD_STACK_SIZE);
static struct k_thread can_sender_thread;
static bool can_sender_started;
static K_MUTEX_DEFINE(can_sender_start_lock);

static void can_sender_main(void *p1, void *p2, void *p3)
{
    struct can_sender_item item;

    ARG_UNUSED(p1);
    ARG_UNUSED(p2);
    ARG_UNUSED(p3);

    while (true) {
        k_msgq_get(&can_sender_queue, &item, K_FOREVER);

        /* Blocks until the frame has been sent or has failed. That may be never, if no
         * other node acknowledges it; the frames behind it wait with it. */
        int error = can_send(item.dev, &item.frame, K_FOREVER, NULL, NULL);
        if (error != 0) {
            LOG_DBG("Frame %x not sent (%d)", item.frame.id, error);
        }
        if (item.callback != NULL) {
            item.callback(error, item.user_data);
        }
    }
}

static void can_sender_start(void)
{
    k_mutex_lock(&can_sender_start_lock, K_FOREVER);
    if (!can_sender_started) {
        k_thread_create(&can_sender_thread, can_sender_stack, K_THREAD_STACK_SIZEOF(can_sender_stack),
                        can_sender_main, NULL, NULL, NULL,
                        K_PRIO_PREEMPT(CONFIG_THINGSET_PLUS_PLUS_CAN_SENDER_THREAD_PRIORITY), 0, K_NO_WAIT);
        k_thread_name_set(&can_sender_thread, "can_sender");
        can_sender_started = true;
    }
    k_mutex_unlock(&can_sender_start_lock);
}

int can_sender_submit(const struct device *dev, const struct can_frame *frame,
                      can_sender_callback_t callback, void *user_data)
{
    struct can_sender_item item = {
        .dev = dev,
        .callback = callback,
        .user_data = user_data,
        .frame = *frame,
    };

    can_sender_start();

    return k_msgq_put(&can_sender_queue, &item, K_NO_WAIT) == 0 ? 0 : -EAGAIN;
}

/*
 * Callers that wait for their frame. Each needs a semaphore to wait on, which has to
 * outlive the wait if the frame is not sent in time; hence a pool, from which a
 * waiter that gave up is returned only once its frame has been dealt with.
 */
enum
{
    WAITER_FREE,
    WAITER_WAITING,
    WAITER_DONE,
    WAITER_GAVE_UP,
};

struct can_sender_waiter
{
    struct k_sem done;
    atomic_t state;
    int error;
};

static struct can_sender_waiter can_sender_waiters[CONFIG_THINGSET_PLUS_PLUS_CAN_SENDER_MAX_WAITERS];

static void can_sender_waiter_callback(int error, void *user_data)
{
    struct can_sender_waiter *waiter = user_data;

    waiter->error = error;
    if (atomic_cas(&waiter->state, WAITER_WAITING, WAITER_DONE)) {
        k_sem_give(&waiter->done);
    }
    else {
        /* nobody is waiting any more */
        atomic_set(&waiter->state, WAITER_FREE);
    }
}

int can_sender_send(const struct device *dev, const struct can_frame *frame, k_timeout_t timeout)
{
    struct can_sender_waiter *waiter = NULL;

    for (size_t i = 0; i < ARRAY_SIZE(can_sender_waiters); i++) {
        if (atomic_cas(&can_sender_waiters[i].state, WAITER_FREE, WAITER_WAITING)) {
            waiter = &can_sender_waiters[i];
            break;
        }
    }
    if (waiter == NULL) {
        return -EBUSY;
    }
    k_sem_init(&waiter->done, 0, 1);

    if (can_sender_submit(dev, frame, can_sender_waiter_callback, waiter) != 0) {
        atomic_set(&waiter->state, WAITER_FREE);
        return -EBUSY;
    }

    if (k_sem_take(&waiter->done, timeout) != 0
        && atomic_cas(&waiter->state, WAITER_WAITING, WAITER_GAVE_UP)) {
        return -EAGAIN;
    }

    /* sent or failed, possibly just as the wait ran out */
    int error = waiter->error;
    atomic_set(&waiter->state, WAITER_FREE);
    return error;
}
