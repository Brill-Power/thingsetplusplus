/*
 * Copyright (c) 2026 Brill Power
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "main.h"

/* The default: the receive callback is called once, with the whole message */
static uint8_t whole_msg[1024];
static size_t arrived_len; /* of the message that the semaphore announces */
static size_t whole_len;   /* of the message that is being read */
static size_t whole_pos;
static K_SEM_DEFINE(whole_sem, 0, 1);
static int8_t recv_last_error;

/* Forgets whatever an earlier test left behind */
static void recv_reset(void)
{
    k_sem_reset(&whole_sem);
    arrived_len = 0;
    whole_len = 0;
    whole_pos = 0;
    recv_last_error = 0;
}

static int blocking_recv(uint8_t *buf, size_t size, k_timeout_t timeout)
{
    if (whole_pos >= whole_len) {
        /* nothing is left of the message before: wait for the next */
        if (k_sem_take(&whole_sem, timeout) != 0) {
            return ISOTP_RECV_TIMEOUT;
        }
        if (recv_last_error != 0) {
            int ret = recv_last_error;
            recv_last_error = 0;
            return ret;
        }
        whole_len = arrived_len;
        whole_pos = 0;
    }

    size_t length = MIN(size, whole_len - whole_pos);
    memcpy(buf, &whole_msg[whole_pos], length);
    whole_pos += length;
    return (int)length;
}

static void isotp_fast_recv_handler(struct net_buf *buffer, int rem_len, struct isotp_fast_addr can_id,
                                    void *arg)
{
    ARG_UNUSED(rem_len);
    ARG_UNUSED(can_id);
    ARG_UNUSED(arg);

    arrived_len = net_buf_linearize(whole_msg, sizeof(whole_msg), buffer, 0, net_buf_frags_len(buffer));
    recv_last_error = 0;
    k_sem_give(&whole_sem);
}

static void isotp_fast_recv_error_handler(int8_t error, struct isotp_fast_addr can_id, void *arg)
{
    ARG_UNUSED(can_id);
    ARG_UNUSED(arg);

    recv_last_error = error;
    k_sem_give(&whole_sem);
}
