/*
 * Copyright (c) 2026 Brill Power
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "can_kernel_objects.h"
#include "../../zephyr/transport_thread.h"
#include <canbus/can_sender.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/atomic.h>

LOG_MODULE_REGISTER(can_sender, CONFIG_THINGSET_PLUS_PLUS_LOG_LEVEL);

static bool can_sender_started;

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

static int can_sender_start(void)
{
    int error = 0;

    k_mutex_lock(&can_sender_start_lock, K_FOREVER);
    if (!can_sender_started) {
        error = thingset_thread_start(&can_sender_thread, can_sender_stack,
                                 K_THREAD_STACK_SIZEOF(can_sender_stack), can_sender_main, NULL,
                                 K_PRIO_PREEMPT(CONFIG_THINGSET_PLUS_PLUS_CAN_SENDER_THREAD_PRIORITY),
                                 "can_sender");
        can_sender_started = (error == 0);
    }
    k_mutex_unlock(&can_sender_start_lock);

    return error;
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

    int error = can_sender_start();
    if (error != 0) {
        return error;
    }

    return k_msgq_put(&can_sender_queue, &item, K_NO_WAIT) == 0 ? 0 : -EAGAIN;
}

/*
 * Callers that wait for their frame. Each needs a semaphore to wait on (that of the
 * same index in can_sender_waiter_sems), which has to outlive the wait if the frame is
 * not sent in time; hence a pool, from which a waiter that gave up is returned only
 * once its frame has been dealt with.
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
    atomic_t state;
    int error;
};

static struct can_sender_waiter can_sender_waiters[CONFIG_THINGSET_PLUS_PLUS_CAN_SENDER_MAX_WAITERS];

static struct k_sem *can_sender_waiter_sem(const struct can_sender_waiter *waiter)
{
    return &can_sender_waiter_sems[waiter - can_sender_waiters];
}

static void can_sender_waiter_callback(int error, void *user_data)
{
    struct can_sender_waiter *waiter = user_data;

    waiter->error = error;
    if (atomic_cas(&waiter->state, WAITER_WAITING, WAITER_DONE)) {
        k_sem_give(can_sender_waiter_sem(waiter));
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
    k_sem_reset(can_sender_waiter_sem(waiter));

    int submitted = can_sender_submit(dev, frame, can_sender_waiter_callback, waiter);
    if (submitted != 0) {
        atomic_set(&waiter->state, WAITER_FREE);
        return submitted == -EAGAIN ? -EBUSY : submitted;
    }

    if (k_sem_take(can_sender_waiter_sem(waiter), timeout) != 0
        && atomic_cas(&waiter->state, WAITER_WAITING, WAITER_GAVE_UP)) {
        return -EAGAIN;
    }

    /* sent or failed, possibly just as the wait ran out */
    int error = waiter->error;
    atomic_set(&waiter->state, WAITER_FREE);
    return error;
}
