/*
 * Copyright (c) 2023 Brill Power
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "main.h"

/* Nothing to forget: unbinding lets go of whatever an earlier test left behind */
static void recv_reset(void)
{}

static int blocking_recv(uint8_t *buf, size_t size, k_timeout_t timeout)
{
    struct can_filter sender = {
        .id = 0,
        .mask = 0,
    };
    return isotp_fast_recv(&ctx, sender, buf, size, timeout);
}

static void isotp_fast_recv_handler(struct net_buf *buffer, int rem_len, struct isotp_fast_addr can_id,
                                    void *arg)
{
    ARG_UNUSED(buffer);
    ARG_UNUSED(rem_len);
    ARG_UNUSED(can_id);
    ARG_UNUSED(arg);
}

static void isotp_fast_recv_error_handler(int8_t error, struct isotp_fast_addr can_id, void *arg)
{
    ARG_UNUSED(error);
    ARG_UNUSED(can_id);
    ARG_UNUSED(arg);
}
