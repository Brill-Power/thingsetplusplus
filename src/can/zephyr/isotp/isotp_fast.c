/*
 * Copyright (c) 2019 Alexander Wachter
 * Copyright (c) 2023 Enphase Energy
 * Copyright (c) 2023-2025 Brill Power
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "isotp_fast_internal.h"
#include <canbus/can_sender.h>
#include <assert.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/byteorder.h>
#include "stdbool.h"

LOG_MODULE_REGISTER(isotp_fast, CONFIG_ISOTP_FAST_LOG_LEVEL);

static void receive_timeout_handler(struct isotp_fast_recv_ctx *rctx);
static void receive_state_machine(struct isotp_fast_recv_ctx *rctx);
static void send_state_machine(struct isotp_fast_send_ctx *sctx);
static void send_timeout_handler(struct isotp_fast_send_ctx *sctx);

/**
 * Determines whether two @ref isotp_fast_addr structures are equal.
 */
static inline bool isotp_fast_addr_equal(struct isotp_fast_addr *left,
                                         struct isotp_fast_addr *right)
{
#ifdef CONFIG_ISOTP_FAST_EXTENDED_ADDRESSING
    return left->ext_id == right->ext_id && left->ext_addr == right->ext_addr;
#else
    return left->ext_id == right->ext_id;
#endif
}

/*
 * The contexts of the transfers in progress. Fixed arrays, so that the ISO-TP thread
 * can go through them to find those whose state machine is due to run.
 */
static struct isotp_fast_send_ctx send_ctxs[CONFIG_ISOTP_FAST_TX_BUF_COUNT];
static struct isotp_fast_recv_ctx recv_ctxs[CONFIG_ISOTP_FAST_RX_BUF_COUNT];

#ifdef ISOTP_FAST_RECEIVE_QUEUE
/* The queues are set up at build time: an unprivileged thread cannot set one up */
#define ISOTP_FAST_RECV_CTX_INIT(i, _)                                                              \
    {                                                                                               \
        .recv_queue = Z_MSGQ_INITIALIZER(recv_ctxs[i].recv_queue, (char *)recv_ctxs[i].recv_queue_pool, \
                                         sizeof(struct net_buf *),                                  \
                                         CONFIG_ISOTP_FAST_RX_MAX_PACKET_COUNT),                    \
    }

static struct isotp_fast_recv_ctx recv_ctxs[] = {
    LISTIFY(CONFIG_ISOTP_FAST_RX_BUF_COUNT, ISOTP_FAST_RECV_CTX_INIT, (, ))
};
#endif

/* Guards isotp_send_ctx_list of every bound context. The ISO-TP thread and the callers of
 * isotp_fast_send() both change them. Never held while a callback runs. */
static K_MUTEX_DEFINE(send_lists_lock);
/* Guards isotp_recv_ctx_list of every bound context. Never held while a callback runs. */
static K_MUTEX_DEFINE(recv_lists_lock);

/* Tells the ISO-TP thread that the state machine of some context is due to run */
static K_SEM_DEFINE(work_sem, 0, 1);
/* Held by the ISO-TP thread while it runs a state machine */
static K_MUTEX_DEFINE(work_lock);

/*
 * Timeouts. A deadline is kept in ticks of uptime, modulo 2^32, which is enough for
 * the ISO-TP timeouts of at most a second or so and can be read and written in one
 * go on a 32-bit CPU.
 */
static uint32_t timer_now(void)
{
    return (uint32_t)k_uptime_ticks();
}

/* Starts, or restarts, a timeout. To be called from the ISO-TP thread only. */
static void timer_start(struct isotp_fast_timer *timer, k_timeout_t timeout)
{
    /* Expires on the tick that is this many ticks on from the current one, as a
     * kernel timer does: up to a tick less than the time asked for. */
    timer->deadline = timer_now() + (uint32_t)timeout.ticks;
    atomic_set(&timer->active, 1);
}

static void timer_stop(struct isotp_fast_timer *timer)
{
    atomic_clear(&timer->active);
}

/* Ticks from now until the deadline; zero or less once it is due */
static int32_t timer_remaining(const struct isotp_fast_timer *timer, uint32_t now)
{
    return (int32_t)(timer->deadline - now);
}

static struct isotp_fast_send_ctx *alloc_send_ctx(void)
{
    for (size_t i = 0; i < ARRAY_SIZE(send_ctxs); i++) {
        if (atomic_cas(&send_ctxs[i].in_use, 0, 1)) {
            atomic_clear(&send_ctxs[i].work_pending);
            atomic_clear(&send_ctxs[i].tx_error);
            return &send_ctxs[i];
        }
    }
    return NULL;
}

static struct isotp_fast_recv_ctx *alloc_recv_ctx(void)
{
    for (size_t i = 0; i < ARRAY_SIZE(recv_ctxs); i++) {
        if (atomic_cas(&recv_ctxs[i].in_use, 0, 1)) {
            atomic_clear(&recv_ctxs[i].work_pending);
            atomic_clear(&recv_ctxs[i].tx_error);
            return &recv_ctxs[i];
        }
    }
    return NULL;
}

/* May be called from any context */
static void set_send_work_pending(struct isotp_fast_send_ctx *sctx)
{
    atomic_set(&sctx->work_pending, 1);
    k_sem_give(&work_sem);
}

static void set_recv_work_pending(struct isotp_fast_recv_ctx *rctx)
{
    atomic_set(&rctx->work_pending, 1);
    k_sem_give(&work_sem);
}

/* Withdraws such a request. Returns once the state machine is neither due to run nor
 * running, unless the caller is itself the state machine. */
static void cancel_send_work(struct isotp_fast_send_ctx *sctx)
{
    k_mutex_lock(&work_lock, K_FOREVER);
    atomic_clear(&sctx->work_pending);
    k_mutex_unlock(&work_lock);
}

static void cancel_recv_work(struct isotp_fast_recv_ctx *rctx)
{
    k_mutex_lock(&work_lock, K_FOREVER);
    atomic_clear(&rctx->work_pending);
    k_mutex_unlock(&work_lock);
}

#ifdef CONFIG_ISOTP_FAST_BLOCKING_RECEIVE
/* The contexts of the callers of isotp_fast_recv() that are waiting for a message */
static struct isotp_fast_recv_await_ctx await_ctxs[CONFIG_ISOTP_FAST_RX_BUF_COUNT];

static struct isotp_fast_recv_await_ctx *alloc_await_ctx(void)
{
    for (size_t i = 0; i < ARRAY_SIZE(await_ctxs); i++) {
        if (atomic_cas(&await_ctxs[i].in_use, 0, 1)) {
            return &await_ctxs[i];
        }
    }
    return NULL;
}
#endif

/* struct net_buf ends in a flexible array for its user data, so room for both is
 * reserved as bytes */
#define ISOTP_FAST_NET_BUF_SIZE ROUND_UP(sizeof(struct net_buf) + sizeof(int), sizeof(void *))

/*
 * Received data is handed over as struct net_buf, but not from a net_buf pool, which a
 * user thread cannot allocate from. These are set up over storage of our own and must
 * not be passed to net_buf_ref() or net_buf_unref().
 */
struct isotp_fast_frag
{
    /** The struct net_buf and its user data, an int: the remaining length of the message */
    uint8_t net_buf[ISOTP_FAST_NET_BUF_SIZE] __aligned(sizeof(void *));
    /** What the net_buf points to: the payload of one CAN frame, less the ISO-TP header byte */
    uint8_t data[CAN_MAX_DLEN - 1];
    atomic_t in_use;
};

/**
 * Pool of buffers for incoming messages. The current implementation
 * sizes these to match the size of a CAN frame less the 1 header byte
 * that ISO-TP consumes. The important configuration options determining
 * the size of the buffer are therefore CONFIG_ISOTP_FAST_RX_BUF_COUNT (i.e. broad
 * number of buffers) and CONFIG_ISOTP_FAST_RX_MAX_PACKET_COUNT (i.e. how big a
 * message does one anticipate receiving).
 */
static struct isotp_fast_frag frags[CONFIG_ISOTP_FAST_RX_MAX_PACKET_COUNT];

static struct net_buf *frag_alloc(void)
{
    for (size_t i = 0; i < ARRAY_SIZE(frags); i++) {
        if (atomic_cas(&frags[i].in_use, 0, 1)) {
            struct net_buf *buf = (struct net_buf *)frags[i].net_buf;

            memset(frags[i].net_buf, 0, sizeof(frags[i].net_buf));
            buf->ref = 1;
            buf->user_data_size = sizeof(int);
            buf->__buf = frags[i].data;
            buf->data = frags[i].data;
            buf->size = sizeof(frags[i].data);
            return buf;
        }
    }
    return NULL;
}

static void frag_free(struct net_buf *buf)
{
    while (buf != NULL) {
        struct isotp_fast_frag *frag = CONTAINER_OF((uint8_t *)buf, struct isotp_fast_frag, net_buf[0]);

        buf = buf->frags;
        atomic_clear(&frag->in_use);
    }
}

#ifndef ISOTP_FAST_RECEIVE_QUEUE
static void frag_append(struct net_buf *head, struct net_buf *buf)
{
    while (head->frags != NULL) {
        head = head->frags;
    }
    head->frags = buf;
}
#else
static void drain_recv_queue(struct isotp_fast_recv_ctx *rctx)
{
    struct net_buf *buf;

    while (k_msgq_get(&rctx->recv_queue, &buf, K_NO_WAIT) == 0) {
        frag_free(buf);
    }
}

/* The buffer then belongs to whoever reads the queue */
static void queue_frag(struct isotp_fast_recv_ctx *rctx)
{
    int *p_rem_len = net_buf_user_data(rctx->frag);

    *p_rem_len = rctx->rem_len;
    if (k_msgq_put(&rctx->recv_queue, &rctx->frag, K_NO_WAIT) != 0) {
        LOG_ERR("Receive queue full; dropping %d bytes", rctx->frag->len);
        frag_free(rctx->frag);
    }
    else {
        LOG_DBG("Enqueued item; remaining length %d, queue size %d", *p_rem_len,
                k_msgq_num_used_get(&rctx->recv_queue));
    }
    rctx->frag = NULL;
    rctx->buffer = NULL;
}
#endif

/* The transfer to an address, if there is one. To be called with send_lists_lock held. */
static struct isotp_fast_send_ctx *find_send_ctx(struct isotp_fast_ctx *ctx, struct isotp_fast_addr tx_addr)
{
    struct isotp_fast_send_ctx *context;

    SYS_SLIST_FOR_EACH_CONTAINER(&ctx->isotp_send_ctx_list, context, node)
    {
        if (isotp_fast_addr_equal(&context->tx_addr, &tx_addr)) {
            return context;
        }
    }
    return NULL;
}

/* A transfer that is yet to be put on the list of its context */
static struct isotp_fast_send_ctx *new_send_ctx(struct isotp_fast_ctx *ctx, struct isotp_fast_addr tx_addr)
{
    struct isotp_fast_send_ctx *context = alloc_send_ctx();

    if (context == NULL) {
        return NULL;
    }
    context->ctx = ctx;
    context->tx_addr = tx_addr;
    context->bs = ctx->opts->bs;
    context->stmin = ctx->opts->stmin;
    context->state = ISOTP_TX_SEND_FF;
    context->error = 0;
    atomic_clear(&context->pending_cb);
    timer_stop(&context->timer);
    LOG_DBG("Created new send context for recipient %x", tx_addr.ext_id);
    return context;
}

static void release_send_ctx(struct isotp_fast_send_ctx *sctx)
{
    atomic_clear(&sctx->work_pending);
    atomic_clear(&sctx->in_use);
}

static void release_recv_ctx(struct isotp_fast_recv_ctx *rctx)
{
    atomic_clear(&rctx->work_pending);
    atomic_clear(&rctx->in_use);
}

static inline void free_send_ctx(struct isotp_fast_send_ctx *sctx)
{
    struct isotp_fast_addr tx_addr = sctx->tx_addr;
    LOG_DBG("Freeing send context %x", tx_addr.ext_id);
    timer_stop(&sctx->timer);
    k_mutex_lock(&send_lists_lock, K_FOREVER);
    sys_slist_find_and_remove(&sctx->ctx->isotp_send_ctx_list, &sctx->node);
    k_mutex_unlock(&send_lists_lock);
    /* The sender thread may yet report on a frame of this transfer. The context is
     * only up for reuse once it has: whichever of the two comes last releases it. */
    atomic_set(&sctx->retired, 1);
    if (atomic_get(&sctx->pending_cb) == 0 && atomic_cas(&sctx->retired, 1, 0)) {
        release_send_ctx(sctx);
    }
    LOG_DBG("Freed send context %x", tx_addr.ext_id);
}

static inline void free_recv_ctx(struct isotp_fast_recv_ctx *rctx)
{
    struct isotp_fast_addr rx_addr = rctx->rx_addr;
    LOG_DBG("Freeing receive context %x", rx_addr.ext_id);
    timer_stop(&rctx->timer);
    k_mutex_lock(&recv_lists_lock, K_FOREVER);
    sys_slist_find_and_remove(&rctx->ctx->isotp_recv_ctx_list, &rctx->node);
    k_mutex_unlock(&recv_lists_lock);
#ifdef ISOTP_FAST_RECEIVE_QUEUE
    /* the buffers that were read are their reader's; those in the queue still, and the
     * one being filled, are freed here */
    drain_recv_queue(rctx);
    frag_free(rctx->frag);
    k_msgq_purge(&rctx->recv_queue);
#else
    frag_free(rctx->buffer);
#endif
    rctx->frag = NULL;
    rctx->buffer = NULL;
    /* as for a send context */
    atomic_set(&rctx->retired, 1);
    if (atomic_get(&rctx->pending_cb) == 0 && atomic_cas(&rctx->retired, 1, 0)) {
        release_recv_ctx(rctx);
    }
    LOG_DBG("Freed receive context %x", rx_addr.ext_id);
}

#ifdef CONFIG_ISOTP_FAST_BLOCKING_RECEIVE
/* Whether a caller of isotp_fast_recv() is reading, or has begun to read, the message */
static bool recv_ctx_is_claimed(struct isotp_fast_recv_ctx *rctx)
{
    struct isotp_fast_recv_await_ctx *awaiter;

    if (rctx->pending) {
        return true;
    }
    SYS_SLIST_FOR_EACH_CONTAINER(&rctx->ctx->wait_recv_list, awaiter, node)
    {
        if (awaiter->rctx == rctx) {
            return true;
        }
    }
    return false;
}

/* Received or failed, and not asked for yet */
static bool recv_ctx_is_unclaimed(struct isotp_fast_recv_ctx *rctx)
{
    return rctx->state == ISOTP_RX_STATE_UNBOUND && !recv_ctx_is_claimed(rctx);
}

static bool evict_unclaimed_recv_ctx(void)
{
    for (size_t i = 0; i < ARRAY_SIZE(recv_ctxs); i++) {
        struct isotp_fast_recv_ctx *rctx = &recv_ctxs[i];

        if (atomic_get(&rctx->in_use) && !atomic_get(&rctx->retired) && recv_ctx_is_unclaimed(rctx)) {
            LOG_DBG("Dropping unclaimed message from %x", rctx->rx_addr.ext_id);
            free_recv_ctx(rctx);
            return true;
        }
    }
    return false;
}
#endif /* CONFIG_ISOTP_FAST_BLOCKING_RECEIVE */

static void free_recv_ctx_if_unowned(struct isotp_fast_recv_ctx *rctx)
{
#ifdef CONFIG_ISOTP_FAST_BLOCKING_RECEIVE
    /* Kept until isotp_fast_recv() has had it. If nobody asks, the next message from the
     * same sender replaces it, or it goes when room is needed (see get_recv_ctx()). */
    ARG_UNUSED(rctx);
#else
    free_recv_ctx(rctx);
#endif
}

static int get_recv_ctx(struct isotp_fast_ctx *ctx, struct isotp_fast_addr rx_addr, bool create_if_not_found,
                        struct isotp_fast_recv_ctx **rctx)
{
    struct isotp_fast_recv_ctx *context;
    struct isotp_fast_recv_ctx *found = NULL;

    k_mutex_lock(&recv_lists_lock, K_FOREVER);
    SYS_SLIST_FOR_EACH_CONTAINER(&ctx->isotp_recv_ctx_list, context, node)
    {
        if (isotp_fast_addr_equal(&context->rx_addr, &rx_addr)) {
            found = context;
            break;
        }
    }
    k_mutex_unlock(&recv_lists_lock);

#ifdef CONFIG_ISOTP_FAST_BLOCKING_RECEIVE
    if (found != NULL && recv_ctx_is_unclaimed(found)) {
        LOG_DBG("Dropping unclaimed message from %x", rx_addr.ext_id);
        free_recv_ctx(found);
        found = NULL;
    }
#endif

    if (found != NULL) {
        context = found;
        LOG_DBG("Found existing receive context %x", rx_addr.ext_id);
        *rctx = context;
        if (context->frag != NULL && context->frag->len == 0) {
            /* the buffer for the frame before was not used */
            return 0;
        }
        context->frag = frag_alloc();
        if (context->frag == NULL) {
            LOG_ERR("No free buffers");
            free_recv_ctx(*rctx);
            return ISOTP_NO_NET_BUF_LEFT;
        }
#ifndef ISOTP_FAST_RECEIVE_QUEUE
        frag_append(context->buffer, context->frag);
#endif
        return 0;
    }

    if (create_if_not_found) {
        context = alloc_recv_ctx();
#ifdef CONFIG_ISOTP_FAST_BLOCKING_RECEIVE
        if (context == NULL && evict_unclaimed_recv_ctx()) {
            context = alloc_recv_ctx();
        }
#endif
        if (context == NULL) {
            LOG_ERR("No space for receive context.");
            return ISOTP_NO_CTX_LEFT;
        }
        context->buffer = frag_alloc();
        if (!context->buffer) {
            atomic_clear(&context->in_use);
            LOG_ERR("No net bufs.");
            return ISOTP_NO_NET_BUF_LEFT;
        }
        context->frag = context->buffer;
        *rctx = context;
        context->ctx = ctx;
        context->state = ISOTP_RX_STATE_WAIT_FF_SF;
        context->rx_addr = rx_addr;
        context->error = 0;
        atomic_clear(&context->pending_cb);
    #ifdef ISOTP_FAST_RECEIVE_QUEUE
        /* emptied when the context was last freed */
        k_msgq_purge(&context->recv_queue);
    #endif
        timer_stop(&context->timer);
        k_mutex_lock(&recv_lists_lock, K_FOREVER);
        sys_slist_append(&ctx->isotp_recv_ctx_list, &context->node);
        k_mutex_unlock(&recv_lists_lock);
        LOG_DBG("Created new receive context %x", rx_addr.ext_id);

        return 0;
    } else {
        return -ESRCH; // no such context, apparently
    }
}

static struct isotp_fast_addr isotp_fast_get_reply_addr(struct isotp_fast_ctx *ctx,
                                                        const struct isotp_fast_addr *addr)
{
    switch (ctx->opts->addressing_mode) {
#ifdef CONFIG_ISOTP_FAST_NORMAL_ADDRESSING
        case ISOTP_FAST_ADDRESSING_MODE_NORMAL:
            return ctx->tx_addr;
#endif
#ifdef CONFIG_ISOTP_FAST_FIXED_ADDRESSING
        case ISOTP_FAST_ADDRESSING_MODE_FIXED:
            return isotp_fast_get_tx_addr_fixed(addr);
#endif
#ifdef CONFIG_ISOTP_FAST_EXTENDED_ADDRESSING
        case ISOTP_FAST_ADDRESSING_MODE_EXTENDED:
            return (struct isotp_fast_addr){
                .ext_addr = addr->ext_addr, // is this right?
            };
#ifdef CONFIG_ISOTP_FAST_FIXED_ADDRESSING
        case ISOTP_FAST_ADDRESSING_MODE_FIXED | ISOTP_FAST_ADDRESSING_MODE_EXTENDED:
            struct isotp_fast_addr result = isotp_fast_get_tx_addr_fixed(addr);
            result.ext_addr = addr->ext_addr;
            return result;
#endif /* CONFIG_ISOTP_FAST_FIXED_ADDRESSING */
#endif /* CONFIG_ISOTP_FAST_EXTENDED_ADDRESSING */
#ifdef CONFIG_ISOTP_FAST_CUSTOM_ADDRESSING
        case ISOTP_FAST_ADDRESSING_MODE_CUSTOM:
            return ctx->get_tx_addr_callback(addr);
#endif /* CONFIG_ISOTP_FAST_CUSTOM_ADDRESSING */
    }

    /*
     * This cannot be reached unless addressing_mode was set to an invalid value. As C cannot
     * guarantee that no invalid value is set to the enum, we still need to return something to
     * avoid a warning for -Wreturn-type.
     */
    return *addr;
}

static void receive_report_error(struct isotp_fast_recv_ctx *rctx, int8_t err)
{
    rctx->state = ISOTP_RX_STATE_ERR;
    rctx->error = err;
}

static void send_report_error(struct isotp_fast_send_ctx *sctx, int8_t err)
{
    sctx->state = ISOTP_TX_ERR;
    sctx->error = err;
}

static inline uint32_t receive_get_ff_length(uint8_t *data)
{
    uint32_t len;
    uint8_t pci = data[0];

    len = ((pci & ISOTP_PCI_FF_DL_UPPER_MASK) << 8) | data[1];

    /* Jumbo packet (32 bit length)*/
    /* TODO: this probably isn't supported at the moment, given that max length is 4095 */
    if (!len) {
        len = UNALIGNED_GET((uint32_t *)data);
        len = sys_be32_to_cpu(len);
    }

    return len;
}

static inline uint32_t receive_get_sf_length(uint8_t *data, int *index)
{
    uint8_t len = data[0] & ISOTP_PCI_SF_DL_MASK;
    (*index)++;

    /* Single frames > 16 bytes (CAN-FD only) */
    if (IS_ENABLED(CONFIG_CAN_FD_MODE) && !len) {
        len = data[1];
        (*index)++;
    }

    return len;
}

/* Runs in the sender thread: only marks the state machine as due to run */
static void receive_can_tx(int error, void *arg)
{
    struct isotp_fast_recv_ctx *rctx = (struct isotp_fast_recv_ctx *)arg;

    if (error != 0) {
        atomic_cas(&rctx->tx_error, 0, error);
    }

    if (atomic_dec(&rctx->pending_cb) == 1 && atomic_cas(&rctx->retired, 1, 0)) {
        /* the transfer is over already */
        release_recv_ctx(rctx);
        return;
    }

    if (error != 0) {
        set_recv_work_pending(rctx);
    }
}

static void receive_send_fc(struct isotp_fast_recv_ctx *rctx, uint8_t fs)
{
    struct isotp_fast_addr reply_addr = isotp_fast_get_reply_addr(rctx->ctx, &rctx->rx_addr);
    /* swap bus and address for FC frame */
    struct can_frame frame = {
        .flags =
            CAN_FRAME_IDE | ((rctx->ctx->opts->flags & ISOTP_MSG_FDF) != 0 ? CAN_FRAME_FDF : 0),
        .id = reply_addr.ext_id,
    };
    uint8_t *data = frame.data;
    uint8_t payload_len;
    int ret;

    __ASSERT_NO_MSG(!(fs & ISOTP_PCI_TYPE_MASK));

    *data++ = ISOTP_PCI_TYPE_FC | fs;
    *data++ = rctx->ctx->opts->bs;
    *data++ = rctx->ctx->opts->stmin;
    payload_len = data - frame.data;
    frame.dlc = can_bytes_to_dlc(payload_len);

    atomic_inc(&rctx->pending_cb);
    ret = can_sender_submit(rctx->ctx->can_dev, &frame, receive_can_tx, rctx);
    if (ret) {
        /* no report will come for it */
        atomic_dec(&rctx->pending_cb);
        LOG_ERR("Can't send FC, (%d)", ret);
        receive_report_error(rctx, ISOTP_N_TIMEOUT_A);
        receive_state_machine(rctx);
    }
}

#ifdef CONFIG_ISOTP_FAST_BLOCKING_RECEIVE
static void notify_waiting_receiver(struct isotp_fast_recv_ctx *rctx)
{
    struct isotp_fast_recv_await_ctx *awaiter;
    SYS_SLIST_FOR_EACH_CONTAINER(&rctx->ctx->wait_recv_list, awaiter, node)
    {
        if ((awaiter->sender.id & awaiter->sender.mask)
            == (rctx->rx_addr.ext_id & awaiter->sender.mask))
        {
            LOG_DBG("Matched waiting receiver %x:%x to sender %x", awaiter->sender.id,
                    awaiter->sender.mask, rctx->rx_addr.ext_id);
            awaiter->rctx = rctx;
            rctx->pending = true;
            if (rctx->error) {
                /* What had arrived and has not been read is of no use any more. Purging
                 * the queue also wakes a receiver that is waiting for more, so that it
                 * sees the error. */
                drain_recv_queue(rctx);
                k_msgq_purge(&rctx->recv_queue);
            }
            if (k_sem_count_get(&awaiter->sem) == 0) {
                k_sem_give(&awaiter->sem);
            }
            return;
        }
    }

    LOG_DBG("No matching receiver for sender %x", rctx->rx_addr.ext_id);
}
#endif

static void receive_state_machine(struct isotp_fast_recv_ctx *rctx)
{
    int tx_error = (int)atomic_set(&rctx->tx_error, 0);
    if (tx_error != 0) {
        LOG_ERR("Error sending FC frame (%d)", tx_error);
        receive_report_error(rctx, ISOTP_N_ERROR);
    }

#ifdef CONFIG_ISOTP_FAST_PER_FRAME_DISPATCH
    struct net_buf *frag;
    while (k_msgq_get(&rctx->recv_queue, &frag, K_NO_WAIT) == 0) {
        int *p_rem_len = net_buf_user_data(frag);
        LOG_DBG("Remaining length %d (%d), enqueued %d", *p_rem_len, rctx->rem_len,
                k_msgq_num_used_get(&rctx->recv_queue));
        rctx->ctx->recv_callback(frag, *p_rem_len, rctx->rx_addr, rctx->ctx->recv_cb_arg);
        frag_free(frag);
    }
#endif

    switch (rctx->state) {
        case ISOTP_RX_STATE_PROCESS_SF:
            LOG_DBG("SM process SF of length %d", rctx->rem_len);
            rctx->rem_len = 0;
            rctx->state = ISOTP_RX_STATE_RECYCLE;
#ifdef CONFIG_ISOTP_FAST_BLOCKING_RECEIVE
            notify_waiting_receiver(rctx);
#endif
            receive_state_machine(rctx);
            break;

        case ISOTP_RX_STATE_PROCESS_FF:
            LOG_DBG("SM process FF. Remaining length: %d", rctx->rem_len);
            if (rctx->ctx->opts->bs == 0
                && rctx->rem_len > CONFIG_ISOTP_FAST_RX_MAX_PACKET_COUNT * (CAN_MAX_DLEN - 1))
            {
                LOG_ERR("Pkt length is %d but buffer has only %d bytes", rctx->rem_len,
                        CONFIG_ISOTP_FAST_RX_MAX_PACKET_COUNT * (CAN_MAX_DLEN - 1));
                receive_report_error(rctx, ISOTP_N_BUFFER_OVERFLW);
                receive_state_machine(rctx);
                break;
            }
#ifdef CONFIG_ISOTP_FAST_BLOCKING_RECEIVE
            notify_waiting_receiver(rctx);
#endif

            if (rctx->ctx->opts->bs) {
                rctx->bs = rctx->ctx->opts->bs;
            }

            rctx->wft = ISOTP_WFT_FIRST;
            rctx->state = ISOTP_RX_STATE_TRY_ALLOC;
            __fallthrough;
        case ISOTP_RX_STATE_TRY_ALLOC:
            LOG_DBG("SM try to allocate");
            timer_stop(&rctx->timer);

#ifdef CONFIG_ISOTP_FAST_BLOCKING_RECEIVE
            notify_waiting_receiver(rctx);
#endif

            rctx->state = ISOTP_RX_STATE_SEND_FC;
            __fallthrough;
        case ISOTP_RX_STATE_SEND_FC:
            LOG_DBG("SM send CTS FC frame");
            receive_send_fc(rctx, ISOTP_PCI_FS_CTS);
            timer_start(&rctx->timer, K_MSEC(ISOTP_CR_TIMEOUT_MS));
            rctx->state = ISOTP_RX_STATE_WAIT_CF;
            break;

        case ISOTP_RX_STATE_SEND_WAIT:
            if (++rctx->wft < CONFIG_ISOTP_WFTMAX) {
                LOG_DBG("Send wait frame number %d", rctx->wft);
                receive_send_fc(rctx, ISOTP_PCI_FS_WAIT);
                timer_start(&rctx->timer, K_MSEC(ISOTP_ALLOC_TIMEOUT_MS));
                rctx->state = ISOTP_RX_STATE_TRY_ALLOC;
                break;
            }

            LOG_ERR("Sent %d wait frames. Giving up to alloc now", rctx->wft);
            receive_report_error(rctx, ISOTP_N_BUFFER_OVERFLW);
            __fallthrough;
        case ISOTP_RX_STATE_ERR:
            // LOG_DBG("SM ERR state. err nr: %d", ctx->error_nr);
            timer_stop(&rctx->timer);
            if (rctx->ctx->recv_error_callback) {
                rctx->ctx->recv_error_callback(rctx->error, rctx->rx_addr, rctx->ctx->recv_cb_arg);
            }
#ifdef CONFIG_ISOTP_FAST_BLOCKING_RECEIVE
            notify_waiting_receiver(rctx);
#endif
            if (rctx->error == ISOTP_N_BUFFER_OVERFLW) {
                receive_send_fc(rctx, ISOTP_PCI_FS_OVFLW);
            }

            // net_buf_unref(ctx->buffer);
            // ctx->buffer = NULL;
            // ctx->state = ISOTP_RX_STATE_RECYCLE;
            rctx->state = ISOTP_RX_STATE_UNBOUND;
            free_recv_ctx_if_unowned(rctx);
            break;
        case ISOTP_RX_STATE_RECYCLE:
#ifndef ISOTP_FAST_RECEIVE_QUEUE
            LOG_DBG("Message complete; dispatching");
            rctx->ctx->recv_callback(rctx->buffer, 0, rctx->rx_addr, rctx->ctx->recv_cb_arg);
#endif
#ifdef CONFIG_ISOTP_FAST_BLOCKING_RECEIVE
            notify_waiting_receiver(rctx);
#endif
            rctx->state = ISOTP_RX_STATE_UNBOUND;
            free_recv_ctx_if_unowned(rctx);
            break;
        case ISOTP_RX_STATE_UNBOUND:
            break;

        default:
            break;
    }
}

/* Returns false if the frame is not the start of a message, and is to be ignored */
static bool process_ff_sf(struct isotp_fast_recv_ctx *rctx, struct can_frame *frame)
{
    int index = 0;
    uint8_t payload_len;

    switch (frame->data[index] & ISOTP_PCI_TYPE_MASK) {
        case ISOTP_PCI_TYPE_FF:
            LOG_DBG("Got FF IRQ");
            if (frame->dlc != ISOTP_FF_DL_MIN) {
                LOG_DBG("FF DLC invalid. Ignore");
                return false;
            }

            rctx->rem_len = receive_get_ff_length(frame->data);
            rctx->state = ISOTP_RX_STATE_PROCESS_FF;
            rctx->sn_expected = 1;
            index += 2;
            payload_len = CAN_MAX_DLEN - index;
            LOG_DBG("FF total length %d, FF len %d", rctx->rem_len, payload_len);
            break;

        case ISOTP_PCI_TYPE_SF:
            LOG_DBG("Got SF IRQ");
            rctx->rem_len = receive_get_sf_length(frame->data, &index);
            if (rctx->rem_len == 0 || rctx->rem_len > can_dlc_to_bytes(frame->dlc) - index) {
                LOG_DBG("SF DL does not fit. Ignore");
                return false;
            }
            payload_len = rctx->rem_len;
            LOG_DBG("SF length %d", payload_len);

            rctx->state = ISOTP_RX_STATE_PROCESS_SF;
            break;

        default:
            LOG_DBG("Got unexpected frame. Ignore");
            receive_report_error(rctx, ISOTP_N_UNEXP_PDU);
            return true;
    }

    LOG_DBG("Adding %d", payload_len);
    net_buf_add_mem(rctx->frag, &frame->data[index], payload_len);
    rctx->rem_len -= payload_len;
#ifdef ISOTP_FAST_RECEIVE_QUEUE
    queue_frag(rctx);
#endif
    return true;
}

static void process_cf(struct isotp_fast_recv_ctx *rctx, struct can_frame *frame)
{
    int index = 0;
    uint32_t data_len;

    if ((frame->data[index] & ISOTP_PCI_TYPE_MASK) != ISOTP_PCI_TYPE_CF) {
        LOG_DBG("Waiting for CF but got something else (%d)",
                frame->data[index] >> ISOTP_PCI_TYPE_POS);
        LOG_DBG("%x %x %x %x %x %x %x %x ...", frame->data[0], frame->data[1], frame->data[2], frame->data[3], frame->data[4], frame->data[5], frame->data[6], frame->data[7]);
        receive_report_error(rctx, ISOTP_N_UNEXP_PDU);
        set_recv_work_pending(rctx);
        return;
    }

    timer_start(&rctx->timer, K_MSEC(ISOTP_CR_TIMEOUT_MS));

    if ((frame->data[index++] & ISOTP_PCI_SN_MASK) != rctx->sn_expected++) {
        LOG_ERR("Sequence number mismatch");
        receive_report_error(rctx, ISOTP_N_WRONG_SN);
        set_recv_work_pending(rctx);
        return;
    }

    LOG_DBG("Got CF irq. Appending data");
    data_len = MIN(rctx->rem_len, can_dlc_to_bytes(frame->dlc) - index);
    net_buf_add_mem(rctx->frag, &frame->data[index], data_len);
    rctx->rem_len -= data_len;
#ifdef ISOTP_FAST_RECEIVE_QUEUE
    queue_frag(rctx);
#endif
    LOG_DBG("Added %d bytes; %d bytes remaining", data_len, rctx->rem_len);

    if (rctx->rem_len == 0) {
        rctx->state = ISOTP_RX_STATE_RECYCLE;
        set_recv_work_pending(rctx); // to dispatch complete message
        return;
    }

    if (rctx->ctx->opts->bs && !--rctx->bs) {
        LOG_DBG("Block is complete. Allocate new buffer");
        rctx->bs = rctx->ctx->opts->bs;
        // rctx->ctx->recv_callback(rctx->buffer, rctx->rem_len, rctx->rx_addr,
        // rctx->ctx->recv_cb_arg);
        rctx->state = ISOTP_RX_STATE_TRY_ALLOC;
    }
}

static void receive_timeout_handler(struct isotp_fast_recv_ctx *rctx)
{
    switch (rctx->state) {
        case ISOTP_RX_STATE_WAIT_CF:
            LOG_ERR("Timeout while waiting for CF");
            receive_report_error(rctx, ISOTP_N_TIMEOUT_CR);
            break;

        case ISOTP_RX_STATE_TRY_ALLOC:
            rctx->state = ISOTP_RX_STATE_SEND_WAIT;
            break;

        default:
            break;
    }

    set_recv_work_pending(rctx);
}

static void receive_can_rx(struct isotp_fast_ctx *ctx, struct isotp_fast_addr sender_addr, struct can_frame *frame)
{
    size_t index = 0;
    bool create_context = (frame->data[index] & ISOTP_PCI_TYPE_MASK) == ISOTP_PCI_TYPE_FF ||
        (frame->data[index] & ISOTP_PCI_TYPE_MASK) == ISOTP_PCI_TYPE_SF;
    struct isotp_fast_recv_ctx *rctx;
    int result = get_recv_ctx(ctx, sender_addr, create_context, &rctx);
    if (result == -ESRCH)
    {
        LOG_ERR("No existing context for continuing frame");
        LOG_DBG("%x %x %x %x %x %x %x %x ...", frame->data[0], frame->data[1], frame->data[2], frame->data[3], frame->data[4], frame->data[5], frame->data[6], frame->data[7]);
        return;
    }
    else if (result != 0)
    {
        LOG_ERR("RX buffer full");
        return;
    }

    switch (rctx->state) {
        case ISOTP_RX_STATE_WAIT_FF_SF:
            if (!process_ff_sf(rctx, frame)) {
                /* not the start of a message */
                free_recv_ctx(rctx);
                return;
            }
            break;

        case ISOTP_RX_STATE_WAIT_CF:
            process_cf(rctx, frame);
            /* still waiting for more CF */
            if (rctx->state == ISOTP_RX_STATE_WAIT_CF) {
                return;
            }
            break;

        default:
            LOG_DBG("Got a frame in a state where it is unexpected.");
    }

    set_recv_work_pending(rctx);
}

static inline void prepare_frame(struct can_frame *frame, struct isotp_fast_ctx *ctx,
                                 struct isotp_fast_addr can_id, int *index)
{
    frame->id = can_id.ext_id;
    frame->flags = CAN_FRAME_IDE | ((ctx->opts->flags & ISOTP_MSG_FDF) != 0 ? CAN_FRAME_FDF : 0);
#ifdef CONFIG_ISOTP_FAST_EXTENDED_ADDRESSING
    frame->data[index++] = can_id.ext_addr;
#endif
}

static k_timeout_t stmin_to_timeout(uint8_t stmin)
{
    /* According to ISO 15765-2 stmin should be 127ms if value is corrupt */
    if (stmin > ISOTP_STMIN_MAX || (stmin > ISOTP_STMIN_MS_MAX && stmin < ISOTP_STMIN_US_BEGIN)) {
        return K_MSEC(ISOTP_STMIN_MS_MAX);
    }

    if (stmin >= ISOTP_STMIN_US_BEGIN) {
        return K_USEC((stmin + 1 - ISOTP_STMIN_US_BEGIN) * 100U);
    }

    return K_MSEC(stmin);
}

static void send_process_fc(struct isotp_fast_send_ctx *sctx, struct can_frame *frame)
{
    uint8_t *data = frame->data;

    if ((*data & ISOTP_PCI_TYPE_MASK) != ISOTP_PCI_TYPE_FC) {
        LOG_ERR("Got unexpected PDU expected FC from %x", frame->id);
        send_report_error(sctx, ISOTP_N_UNEXP_PDU);
        return;
    }

    switch (*data++ & ISOTP_PCI_FS_MASK) {
        case ISOTP_PCI_FS_CTS:
            sctx->state = ISOTP_TX_SEND_CF;
            sctx->wft = 0;
            sctx->bs = *data++;
            sctx->stmin = *data++;
            LOG_DBG("Got CTS. BS: %d, STmin: %d", sctx->bs, sctx->stmin);
            break;

        case ISOTP_PCI_FS_WAIT:
            LOG_DBG("Got WAIT frame");
            timer_start(&sctx->timer, K_MSEC(ISOTP_BS_TIMEOUT_MS));
            if (sctx->wft >= CONFIG_ISOTP_WFTMAX) {
                LOG_WRN("Got too many wait frames");
                send_report_error(sctx, ISOTP_N_WFT_OVRN);
            }

            sctx->wft++;
            break;

        case ISOTP_PCI_FS_OVFLW:
            LOG_ERR("Got overflow FC frame from %x", frame->id);
            send_report_error(sctx, ISOTP_N_BUFFER_OVERFLW);
            break;

        default:
            send_report_error(sctx, ISOTP_N_INVALID_FS);
    }
}

static void send_can_rx(struct isotp_fast_send_ctx *sctx, struct can_frame *frame)
{
    if (sctx->state == ISOTP_TX_WAIT_FC) {
        timer_stop(&sctx->timer);
        send_process_fc(sctx, frame);
    }
    else {
        LOG_ERR("Got unexpected PDU from %x (current state: %d)", frame->id, sctx->state);
        send_report_error(sctx, ISOTP_N_UNEXP_PDU);
    }

    set_send_work_pending(sctx);
}

/*
 * Place received frames into a queue that is bound to a context and service them
 * from a thread. 
 */
struct isotp_fast_rx_queue
{
    struct k_msgq msgq;
    struct can_frame frames[CONFIG_ISOTP_FAST_RX_QUEUE_DEPTH];
    /* The context that the queue is bound to; NULL if the queue is free */
    struct isotp_fast_ctx *ctx;
};

static struct isotp_fast_rx_queue rx_queues[CONFIG_ISOTP_FAST_MAX_BINDINGS];

/* The queues are set up at build time: an unprivileged thread cannot set one up */
#define ISOTP_FAST_RX_QUEUE_INIT(i, _)                                                    \
    {                                                                                     \
        .msgq = Z_MSGQ_INITIALIZER(rx_queues[i].msgq, (char *)rx_queues[i].frames,        \
                                   sizeof(struct can_frame), CONFIG_ISOTP_FAST_RX_QUEUE_DEPTH), \
    }

static struct isotp_fast_rx_queue rx_queues[] = {
    LISTIFY(CONFIG_ISOTP_FAST_MAX_BINDINGS, ISOTP_FAST_RX_QUEUE_INIT, (, ))
};
/* guards the assignment of queues to contexts, and the processing of a frame */
static K_MUTEX_DEFINE(rx_queues_lock);

static K_THREAD_STACK_DEFINE(isotp_fast_thread_stack, CONFIG_ISOTP_FAST_THREAD_STACK_SIZE);
static struct k_thread isotp_fast_thread;
static bool isotp_fast_thread_started;

static void process_frame(struct isotp_fast_ctx *ctx, struct can_frame *frame);

/* Each check is made with the lock held, so that unbind cannot free the context before its handler runs */
static void run_expired_timers(void)
{
    uint32_t now = timer_now();

    for (size_t i = 0; i < ARRAY_SIZE(recv_ctxs); i++) {
        struct isotp_fast_recv_ctx *rctx = &recv_ctxs[i];

        k_mutex_lock(&work_lock, K_FOREVER);
        if (atomic_get(&rctx->in_use) && !atomic_get(&rctx->retired) && atomic_get(&rctx->timer.active)
            && timer_remaining(&rctx->timer, now) <= 0) {
            timer_stop(&rctx->timer);
            receive_timeout_handler(rctx);
        }
        k_mutex_unlock(&work_lock);
    }

    for (size_t i = 0; i < ARRAY_SIZE(send_ctxs); i++) {
        struct isotp_fast_send_ctx *sctx = &send_ctxs[i];

        k_mutex_lock(&work_lock, K_FOREVER);
        if (atomic_get(&sctx->in_use) && !atomic_get(&sctx->retired) && atomic_get(&sctx->timer.active)
            && timer_remaining(&sctx->timer, now) <= 0) {
            timer_stop(&sctx->timer);
            send_timeout_handler(sctx);
        }
        k_mutex_unlock(&work_lock);
    }
}

/* Until the earliest deadline of a transfer */
static k_timeout_t next_timer_timeout(void)
{
    int64_t uptime = k_uptime_ticks();
    uint32_t now = (uint32_t)uptime;
    int32_t earliest = INT32_MAX;

    for (size_t i = 0; i < ARRAY_SIZE(recv_ctxs); i++) {
        if (atomic_get(&recv_ctxs[i].in_use) && atomic_get(&recv_ctxs[i].timer.active)) {
            earliest = MIN(earliest, timer_remaining(&recv_ctxs[i].timer, now));
        }
    }
    for (size_t i = 0; i < ARRAY_SIZE(send_ctxs); i++) {
        if (atomic_get(&send_ctxs[i].in_use) && atomic_get(&send_ctxs[i].timer.active)) {
            earliest = MIN(earliest, timer_remaining(&send_ctxs[i].timer, now));
        }
    }

    if (earliest == INT32_MAX) {
        return K_FOREVER;
    }
    if (earliest <= 0) {
        return K_NO_WAIT;
    }
    /* absolute: a relative timeout would be rounded up again */
    return K_TIMEOUT_ABS_TICKS(uptime + earliest);
}

/* Work asked for while this runs is picked up here or, the semaphore being given again, next time */
static void run_pending_work(void)
{
    for (size_t i = 0; i < ARRAY_SIZE(recv_ctxs); i++) {
        struct isotp_fast_recv_ctx *rctx = &recv_ctxs[i];

        k_mutex_lock(&work_lock, K_FOREVER);
        if (atomic_get(&rctx->in_use) && !atomic_get(&rctx->retired)
            && atomic_cas(&rctx->work_pending, 1, 0)) {
            receive_state_machine(rctx);
        }
        k_mutex_unlock(&work_lock);
    }

    for (size_t i = 0; i < ARRAY_SIZE(send_ctxs); i++) {
        struct isotp_fast_send_ctx *sctx = &send_ctxs[i];

        k_mutex_lock(&work_lock, K_FOREVER);
        if (atomic_get(&sctx->in_use) && !atomic_get(&sctx->retired)
            && atomic_cas(&sctx->work_pending, 1, 0)) {
            send_state_machine(sctx);
        }
        k_mutex_unlock(&work_lock);
    }
}

static void isotp_fast_thread_main(void *p1, void *p2, void *p3)
{
    struct k_poll_event events[ARRAY_SIZE(rx_queues) + 1];
    struct k_poll_event *work_event = &events[ARRAY_SIZE(rx_queues)];

    ARG_UNUSED(p1);
    ARG_UNUSED(p2);
    ARG_UNUSED(p3);

    /* All queues are waited on, bound or not: nothing arrives in a free one */
    for (size_t i = 0; i < ARRAY_SIZE(rx_queues); i++) {
        k_poll_event_init(&events[i], K_POLL_TYPE_MSGQ_DATA_AVAILABLE, K_POLL_MODE_NOTIFY_ONLY,
                          &rx_queues[i].msgq);
    }
    k_poll_event_init(work_event, K_POLL_TYPE_SEM_AVAILABLE, K_POLL_MODE_NOTIFY_ONLY, &work_sem);

    while (true) {
        k_poll(events, ARRAY_SIZE(events), next_timer_timeout());

        /* a timeout handler asks for the state machine to run, hence first */
        run_expired_timers();

        work_event->state = K_POLL_STATE_NOT_READY;
        if (k_sem_take(&work_sem, K_NO_WAIT) == 0) {
            run_pending_work();
        }

        for (size_t i = 0; i < ARRAY_SIZE(rx_queues); i++) {
            struct isotp_fast_rx_queue *queue = &rx_queues[i];
            struct can_frame frame;

            events[i].state = K_POLL_STATE_NOT_READY;

            while (k_msgq_get(&queue->msgq, &frame, K_NO_WAIT) == 0) {
                k_mutex_lock(&rx_queues_lock, K_FOREVER);
                if (queue->ctx != NULL) {
                    k_mutex_lock(&work_lock, K_FOREVER);
                    process_frame(queue->ctx, &frame);
                    k_mutex_unlock(&work_lock);
                }
                k_mutex_unlock(&rx_queues_lock);
            }
        }
    }
}

/* Gives the context a free queue, and starts the thread if this is the first use */
static struct isotp_fast_rx_queue *acquire_rx_queue(struct isotp_fast_ctx *ctx)
{
    struct isotp_fast_rx_queue *queue = NULL;

    k_mutex_lock(&rx_queues_lock, K_FOREVER);

    if (!isotp_fast_thread_started) {
        k_thread_create(&isotp_fast_thread, isotp_fast_thread_stack,
                        K_THREAD_STACK_SIZEOF(isotp_fast_thread_stack), isotp_fast_thread_main,
                        NULL, NULL, NULL, K_PRIO_PREEMPT(CONFIG_ISOTP_FAST_THREAD_PRIORITY), 0,
                        K_NO_WAIT);
        k_thread_name_set(&isotp_fast_thread, "isotp_fast");
        isotp_fast_thread_started = true;
    }

    for (size_t i = 0; i < ARRAY_SIZE(rx_queues); i++) {
        if (rx_queues[i].ctx == NULL) {
            queue = &rx_queues[i];
            k_msgq_purge(&queue->msgq);
            queue->ctx = ctx;
            break;
        }
    }

    k_mutex_unlock(&rx_queues_lock);

    return queue;
}

static void release_rx_queue(struct isotp_fast_ctx *ctx)
{
    k_mutex_lock(&rx_queues_lock, K_FOREVER);
    if (ctx->rx_queue != NULL) {
        ctx->rx_queue->ctx = NULL;
        k_msgq_purge(&ctx->rx_queue->msgq);
        ctx->rx_queue = NULL;
    }
    k_mutex_unlock(&rx_queues_lock);
}

/* Routes a received frame to the transfer that it belongs to */
static void process_frame(struct isotp_fast_ctx *ctx, struct can_frame *frame)
{
    int index = 0;
    struct isotp_fast_addr sender_addr = {
        .ext_id = frame->id,
#ifdef CONFIG_ISOTP_FAST_EXTENDED_ADDRESSING
        .ext_addr = frame->data[index++],
#endif
    };
    struct isotp_fast_addr reply_addr = isotp_fast_get_reply_addr(ctx, &sender_addr);

    if ((frame->data[index++] & ISOTP_PCI_TYPE_MASK) == ISOTP_PCI_TYPE_FC) {
        LOG_DBG("Got flow control frame from %x", frame->id);
        /* inbound flow control for a message we are currently transmitting */
        struct isotp_fast_send_ctx *sctx;
        k_mutex_lock(&send_lists_lock, K_FOREVER);
        sctx = find_send_ctx(ctx, reply_addr);
        k_mutex_unlock(&send_lists_lock);
        if (sctx == NULL) {
            LOG_DBG("Ignoring flow control frame from %x", frame->id);
            return;
        }
        send_can_rx(sctx, frame);
    }
    else {
        receive_can_rx(ctx, sender_addr, frame);
    }
}

/* Runs in the sender thread: only marks the state machine as due to run */
static void send_can_tx_callback(int error, void *arg)
{
    struct isotp_fast_send_ctx *sctx = arg;

    if (error != 0) {
        atomic_cas(&sctx->tx_error, 0, error);
    }

    if (atomic_dec(&sctx->pending_cb) == 1 && atomic_cas(&sctx->retired, 1, 0)) {
        /* the transfer is over already */
        release_send_ctx(sctx);
        return;
    }

    set_send_work_pending(sctx);
}

static inline int send_ff(struct isotp_fast_send_ctx *sctx)
{
    struct can_frame frame;
    int index = 0;
    int ret;
    uint16_t len = sctx->rem_len;

    prepare_frame(&frame, sctx->ctx, sctx->tx_addr, &index);

    if (len > 0xFFF) {
        frame.data[index++] = ISOTP_PCI_TYPE_FF;
        frame.data[index++] = 0;
        frame.data[index++] = (len >> 3 * 8) & 0xFF;
        frame.data[index++] = (len >> 2 * 8) & 0xFF;
        frame.data[index++] = (len >> 8) & 0xFF;
        frame.data[index++] = len & 0xFF;
    }
    else {
        frame.data[index++] = ISOTP_PCI_TYPE_FF | (len >> 8);
        frame.data[index++] = len & 0xFF;
    }

    /* According to ISO FF has sn 0 and is incremented to one
     * although it's not part of the FF frame
     */
    sctx->sn = 1;
    uint16_t size = MIN(CAN_MAX_DLEN - index, len);
    memcpy(&frame.data[index], sctx->data, size);
    sctx->rem_len -= size;
    sctx->data += size;
    frame.dlc = can_bytes_to_dlc(CAN_MAX_DLEN);
    atomic_inc(&sctx->pending_cb);
    ret = can_sender_submit(sctx->ctx->can_dev, &frame, send_can_tx_callback, sctx);
    if (ret != 0) {
        /* no report will come for it */
        atomic_dec(&sctx->pending_cb);
    }
    return ret;
}

static inline int send_cf(struct isotp_fast_send_ctx *sctx)
{
    struct can_frame frame;
    int index = 0;
    int ret;
    uint16_t len;

    prepare_frame(&frame, sctx->ctx, sctx->tx_addr, &index);

    /*sn wraps around at 0xF automatically because it has a 4 bit size*/
    frame.data[index++] = ISOTP_PCI_TYPE_CF | sctx->sn;

    len = MIN(sctx->rem_len, CAN_MAX_DLEN - index);
    memcpy(&frame.data[index], sctx->data, len);
    sctx->rem_len -= len;
    sctx->data += len;

    frame.dlc = can_bytes_to_dlc(len + index);
    atomic_inc(&sctx->pending_cb);
    ret = can_sender_submit(sctx->ctx->can_dev, &frame, send_can_tx_callback, sctx);
    if (ret == 0) {
        sctx->sn++;
        sctx->bs--;
    }
    else {
        /* no report will come for it */
        atomic_dec(&sctx->pending_cb);
    }

    ret = ret ? ret : sctx->rem_len;
    return ret;
}

/* The transfer is ended before it is reported, so that the callback can send to the same
 * address again */
static void finish_send(struct isotp_fast_send_ctx *sctx, int result)
{
    isotp_fast_send_callback_t sent_callback = sctx->ctx->sent_callback;
    struct isotp_fast_addr tx_addr = sctx->tx_addr;
    void *cb_arg = sctx->cb_arg;

    sctx->state = ISOTP_TX_STATE_RESET;
    free_send_ctx(sctx);
    sent_callback(result, tx_addr, cb_arg);
}

static void send_state_machine(struct isotp_fast_send_ctx *sctx)
{
    int ret;

    int tx_error = (int)atomic_set(&sctx->tx_error, 0);
    if (tx_error != 0 && sctx->state != ISOTP_TX_STATE_RESET) {
        LOG_ERR("Error sending frame to %x (%d)", sctx->tx_addr.ext_id, tx_error);
        send_report_error(sctx, (int8_t)tx_error);
    }

    switch (sctx->state) {
        case ISOTP_TX_SEND_FF:
            send_ff(sctx);
            timer_start(&sctx->timer, K_MSEC(ISOTP_BS_TIMEOUT_MS));
            sctx->state = ISOTP_TX_WAIT_FC;
            break;

        case ISOTP_TX_SEND_CF:
            timer_stop(&sctx->timer);
            if (atomic_get(&sctx->pending_cb) > 0) {
                /* one frame at a time: the sender's report on the frame before runs this again */
                break;
            }

            ret = send_cf(sctx);
            if (!ret) {
                sctx->state = ISOTP_TX_WAIT_BACKLOG;
                break;
            }

            if (ret < 0) {
                LOG_ERR("Failed to send CF");
                send_report_error(sctx, ret == -EAGAIN ? ISOTP_N_TIMEOUT_A : ISOTP_N_ERROR);
                set_send_work_pending(sctx);
                break;
            }

            if (sctx->ctx->opts->bs && !sctx->bs) {
                timer_start(&sctx->timer, K_MSEC(ISOTP_BS_TIMEOUT_MS));
                sctx->state = ISOTP_TX_WAIT_FC;
                LOG_DBG("BS reached. Wait for FC again");
            }
            else if (sctx->stmin) {
                sctx->state = ISOTP_TX_WAIT_ST;
            }
            /* else the next frame follows as soon as this one has gone out */
            break;

        case ISOTP_TX_WAIT_ST:
            timer_start(&sctx->timer, stmin_to_timeout(sctx->stmin));
            sctx->state = ISOTP_TX_SEND_CF;
            LOG_DBG("SM wait ST");
            break;

        case ISOTP_TX_ERR:
            LOG_ERR("Aborting TX to %x due to error %d", sctx->tx_addr.ext_id, sctx->error);
            finish_send(sctx, sctx->error);
            break;

            /*
             * We sent this synchronously in isotp_fast_send.
             * case ISOTP_TX_SEND_SF:
             *   __fallthrough;
             * */

        case ISOTP_TX_WAIT_BACKLOG:
            /* sent once the sender has reported on every frame; each report runs this again */
            if (atomic_get(&sctx->pending_cb) > 0) {
                break;
            }
            sctx->state = ISOTP_TX_WAIT_FIN;
            __fallthrough;

        case ISOTP_TX_WAIT_FIN:
            LOG_DBG("SM finish");
            timer_stop(&sctx->timer);

            finish_send(sctx, ISOTP_N_OK);
            break;

        default:
            break;
    }
}

static void send_timeout_handler(struct isotp_fast_send_ctx *sctx)
{
    if (sctx->state != ISOTP_TX_SEND_CF) {
        LOG_ERR("Timed out waiting for FC frame");
        send_report_error(sctx, ISOTP_N_TIMEOUT_BS);
    }

    set_send_work_pending(sctx);
}

static inline void prepare_filter(struct can_filter *filter, uint32_t rx_addr,
                                  const struct isotp_fast_opts *opts)
{
    filter->id = rx_addr;
    uint32_t mask = 0;
#ifdef CONFIG_ISOTP_FAST_CUSTOM_ADDRESSING
    mask = CONFIG_ISOTP_FAST_CUSTOM_ADDRESSING_RX_MASK;
#else
    switch (opts->addressing_mode) {
#ifdef CONFIG_ISOTP_FAST_NORMAL_ADDRESSING
        case ISOTP_FAST_ADDRESSING_MODE_NORMAL:
#endif
#ifdef CONFIG_ISOTP_FAST_EXTENDED_ADDRESSING
        case ISOTP_FAST_ADDRESSING_MODE_EXTENDED:
#endif
#if defined(CONFIG_ISOTP_FAST_NORMAL_ADDRESSING) || defined(CONFIG_ISOTP_FAST_EXTENDED_ADDRESSING)
            mask = CAN_EXT_ID_MASK;
            break;
#endif
#ifdef CONFIG_ISOTP_FAST_FIXED_ADDRESSING
        case ISOTP_FAST_ADDRESSING_MODE_FIXED:
#ifdef CONFIG_ISOTP_FAST_EXTENDED_ADDRESSING
        case ISOTP_FAST_ADDRESSING_MODE_FIXED | ISOTP_FAST_ADDRESSING_MODE_EXTENDED:
#endif /* CONFIG_ISOTP_FAST_EXTENDED_ADDRESSING */
#endif /* CONFIG_ISOTP_FAST_FIXED_ADDRESSING */
#if defined(CONFIG_ISOTP_FAST_FIXED_ADDRESSING) || defined(CONFIG_ISOTP_FAST_EXTENDED_ADDRESSING)
            mask = ISOTP_FIXED_ADDR_RX_MASK;
            break;
#endif
    }
#endif /* CONFIG_ISOTP_FAST_CUSTOM_ADDRESSING */
    filter->mask = opts->rx_mask != 0 ? opts->rx_mask : mask;
    filter->flags = CAN_FILTER_IDE;
}

int isotp_fast_bind(struct isotp_fast_ctx *ctx, const struct device *can_dev,
                    const struct isotp_fast_addr rx_addr, const struct isotp_fast_opts *opts,
                    isotp_fast_recv_callback_t recv_callback, void *recv_cb_arg,
                    isotp_fast_recv_error_callback_t recv_error_callback,
                    isotp_fast_send_callback_t sent_callback)
{
    sys_slist_init(&ctx->isotp_send_ctx_list);
    sys_slist_init(&ctx->isotp_recv_ctx_list);
#ifdef CONFIG_ISOTP_FAST_BLOCKING_RECEIVE
    sys_slist_init(&ctx->wait_recv_list);
#endif

    ctx->can_dev = can_dev;
    ctx->opts = opts;
    ctx->recv_callback = recv_callback;
    ctx->recv_cb_arg = recv_cb_arg;
    ctx->recv_error_callback = recv_error_callback;
    ctx->sent_callback = sent_callback;
    ctx->rx_addr = rx_addr;

    struct can_filter filter;
    prepare_filter(&filter, rx_addr.ext_id, opts);

    ctx->rx_queue = acquire_rx_queue(ctx);
    if (ctx->rx_queue == NULL) {
        LOG_ERR("No RX queue left for %x:%x (see CONFIG_ISOTP_FAST_MAX_BINDINGS)", filter.id,
                filter.mask);
        ctx->filter_id = -1;
        return ISOTP_NO_CTX_LEFT;
    }

    ctx->filter_id = can_add_rx_filter_msgq(ctx->can_dev, &ctx->rx_queue->msgq, &filter);
    if (ctx->filter_id < 0) {
        /* Without this check a full filter table used to be reported as a
         * successful bind, and every subsequent exchange timed out */
        LOG_ERR("Failed to add RX filter for %x:%x (err %d)", filter.id, filter.mask,
                ctx->filter_id);
        release_rx_queue(ctx);
        return ISOTP_NO_FREE_FILTER;
    }

    LOG_DBG("Successfully bound to %x:%x", filter.id, filter.mask);

    return ISOTP_N_OK;
}

#ifdef CONFIG_ISOTP_FAST_BLOCKING_RECEIVE
static void free_recv_await_ctx(struct isotp_fast_ctx *ctx, struct isotp_fast_recv_await_ctx *actx)
{
    sys_slist_find_and_remove(&ctx->wait_recv_list, &actx->node);
    if (actx->partial) {
        frag_free(actx->partial);
    }
    if (actx->rctx) {
        free_recv_ctx(actx->rctx);
    }
    atomic_clear(&actx->in_use);
}
#endif

static void orphan_sent_callback(int result, struct isotp_fast_addr addr, void *arg)
{
    ARG_UNUSED(result);
    ARG_UNUSED(addr);
    ARG_UNUSED(arg);
}

static void orphan_recv_callback(struct net_buf *buffer, int rem_len, struct isotp_fast_addr addr,
                                 void *arg)
{
    ARG_UNUSED(buffer);
    ARG_UNUSED(rem_len);
    ARG_UNUSED(addr);
    ARG_UNUSED(arg);
}

static const struct isotp_fast_opts orphanage_opts = {
    .bs = 0,
    .stmin = 0,
    .flags = 0,
};

static struct isotp_fast_ctx orphanage = {
    .isotp_send_ctx_list = SYS_SLIST_STATIC_INIT(&orphanage.isotp_send_ctx_list),
    .isotp_recv_ctx_list = SYS_SLIST_STATIC_INIT(&orphanage.isotp_recv_ctx_list),
    .can_dev = NULL,
    .filter_id = -1,
    .opts = &orphanage_opts,
    .recv_callback = orphan_recv_callback,
    .recv_cb_arg = NULL,
    .recv_error_callback = NULL,
    .sent_callback = orphan_sent_callback,
};

static void orphan_send_ctx(struct isotp_fast_ctx *owner, struct isotp_fast_send_ctx *sctx)
{
    LOG_WRN("Orphaning send context %x (outstanding CAN callback)", sctx->tx_addr.ext_id);
    k_mutex_lock(&send_lists_lock, K_FOREVER);
    sys_slist_find_and_remove(&owner->isotp_send_ctx_list, &sctx->node);
    /* any later work run takes the TX_ERR path, which frees the context */
    send_report_error(sctx, ISOTP_N_ERROR);
    sctx->cb_arg = NULL;
    sctx->ctx = &orphanage;
    sys_slist_append(&orphanage.isotp_send_ctx_list, &sctx->node);
    k_mutex_unlock(&send_lists_lock);
}

static void orphan_recv_ctx(struct isotp_fast_ctx *owner, struct isotp_fast_recv_ctx *rctx)
{
    LOG_WRN("Orphaning receive context %x (outstanding CAN callback)", rctx->rx_addr.ext_id);
    k_mutex_lock(&recv_lists_lock, K_FOREVER);
    sys_slist_find_and_remove(&owner->isotp_recv_ctx_list, &rctx->node);
    /* no state machine case handles UNBOUND: the context is inert */
    rctx->state = ISOTP_RX_STATE_UNBOUND;
    rctx->ctx = &orphanage;
    sys_slist_append(&orphanage.isotp_recv_ctx_list, &rctx->node);
    k_mutex_unlock(&recv_lists_lock);
}

static struct isotp_fast_send_ctx *first_send_ctx(struct isotp_fast_ctx *ctx)
{
    struct isotp_fast_send_ctx *sctx;

    k_mutex_lock(&send_lists_lock, K_FOREVER);
    sctx = SYS_SLIST_PEEK_HEAD_CONTAINER(&ctx->isotp_send_ctx_list, sctx, node);
    k_mutex_unlock(&send_lists_lock);
    return sctx;
}

static struct isotp_fast_recv_ctx *first_recv_ctx(struct isotp_fast_ctx *ctx)
{
    struct isotp_fast_recv_ctx *rctx;

    k_mutex_lock(&recv_lists_lock, K_FOREVER);
    rctx = SYS_SLIST_PEEK_HEAD_CONTAINER(&ctx->isotp_recv_ctx_list, rctx, node);
    k_mutex_unlock(&recv_lists_lock);
    return rctx;
}

/*
 * Must be called from thread context, and not from the system work queue:
 * it cancels the contexts' work items synchronously
 */
int isotp_fast_unbind(struct isotp_fast_ctx *ctx)
{
    /* stop accepting new inbound frames before tearing anything down */
    if (ctx->filter_id >= 0 && ctx->can_dev) {
        can_remove_rx_filter(ctx->can_dev, ctx->filter_id);
        ctx->filter_id = -1;
        /* returns once the ISO-TP thread is not processing a frame for this context */
        release_rx_queue(ctx);
    }

    /* keeps the ISO-TP thread from ending a transfer of its own accord, which would take it
     * off the lists as they are gone through here */
    k_mutex_lock(&work_lock, K_FOREVER);

#ifdef CONFIG_ISOTP_FAST_BLOCKING_RECEIVE
    struct isotp_fast_recv_await_ctx *actx;
    struct isotp_fast_recv_await_ctx *next;
    SYS_SLIST_FOR_EACH_CONTAINER_SAFE(&ctx->wait_recv_list, actx, next, node)
    {
        free_recv_await_ctx(ctx, actx);
    }
#endif

    /* each transfer leaves the list, freed or orphaned, until none is left */
    struct isotp_fast_recv_ctx *rctx;
    while ((rctx = first_recv_ctx(ctx)) != NULL) {
        timer_stop(&rctx->timer);
        cancel_recv_work(rctx);
        if (atomic_get(&rctx->pending_cb) == 0) {
            /* a callback that fired before the check can only have submitted
             * work; cancel once more now that no further callback can fire */
            cancel_recv_work(rctx);
            free_recv_ctx(rctx);
        }
        else {
            orphan_recv_ctx(ctx, rctx);
        }
    }

    struct isotp_fast_send_ctx *sctx;
    while ((sctx = first_send_ctx(ctx)) != NULL) {
        timer_stop(&sctx->timer);
        cancel_send_work(sctx);
        if (atomic_get(&sctx->pending_cb) == 0) {
            cancel_send_work(sctx);
            finish_send(sctx, ISOTP_N_ERROR);
        }
        else {
            orphan_send_ctx(ctx, sctx);
        }
    }

    k_mutex_unlock(&work_lock);

    return ISOTP_N_OK;
}

#ifdef CONFIG_ISOTP_FAST_BLOCKING_RECEIVE
int isotp_fast_recv(struct isotp_fast_ctx *ctx, struct can_filter sender, uint8_t *buf, size_t size,
                    k_timeout_t timeout)
{
    bool found = false;
    struct isotp_fast_recv_await_ctx *actx;
    int ret;

    /* The transfers belong to the ISO-TP thread as much as to the caller: they are only
     * looked at with the lock held, which is let go of while waiting. */
    k_mutex_lock(&work_lock, K_FOREVER);

    /* first see whether the caller is in the middle of a message */
    SYS_SLIST_FOR_EACH_CONTAINER(&ctx->wait_recv_list, actx, node)
    {
        if (actx->sender.id == sender.id && actx->sender.mask == sender.mask) {
            found = true;
            break;
        }
    }

    if (!found) {
        LOG_DBG("Creating new await context matching sender %x:%x", sender.id, sender.mask);
        actx = alloc_await_ctx();
        if (actx == NULL) {
            k_mutex_unlock(&work_lock);
            return ISOTP_NO_CTX_LEFT;
        }

        actx->sender = sender;
        actx->rctx = NULL;
        actx->partial = NULL;
        k_sem_init(&actx->sem, 0, 1);
        sys_slist_append(&ctx->wait_recv_list, &actx->node);

        /* a message may be on its way, or may have arrived, already */
        struct isotp_fast_recv_ctx *rctx;
        k_mutex_lock(&recv_lists_lock, K_FOREVER);
        SYS_SLIST_FOR_EACH_CONTAINER(&ctx->isotp_recv_ctx_list, rctx, node)
        {
            // TODO: handle extended addressing
            if ((sender.id & sender.mask) == (rctx->rx_addr.ext_id & sender.mask)
                && !recv_ctx_is_claimed(rctx))
            {
                LOG_DBG("Matched await context %x:%x to sender %x", sender.id, sender.mask,
                        rctx->rx_addr.ext_id);
                actx->rctx = rctx;
                rctx->pending = true;
                break;
            }
        }
        k_mutex_unlock(&recv_lists_lock);

        if (actx->rctx == NULL) {
            /* nothing yet, so wait for something to happen */
            LOG_DBG("Waiting for message matching %x:%x", sender.id, sender.mask);
            k_mutex_unlock(&work_lock);
            ret = k_sem_take(&actx->sem, timeout);
            k_mutex_lock(&work_lock, K_FOREVER);
            if (ret != 0 && actx->rctx == NULL) {
                free_recv_await_ctx(ctx, actx);
                k_mutex_unlock(&work_lock);
                LOG_DBG("Timed out waiting for first message");
                return ISOTP_RECV_TIMEOUT;
            }
            LOG_DBG("Matched; processing message");
        }
    }

    struct isotp_fast_recv_ctx *rctx = actx->rctx;
    struct net_buf *frag;
    int pos = 0;
    bool complete = false;

    /* what has been received is handed over before an error is reported */
    while (true) {
        if (actx->partial != NULL) {
            /* the piece that the call before could not take all of */
            frag = actx->partial;
            actx->partial = NULL;
        }
        else {
            ret = k_msgq_get(&rctx->recv_queue, &frag, K_NO_WAIT);
            if (ret != 0) {
                if (rctx->error != 0) {
                    break;
                }
                /* wait for more of the message to arrive */
                k_mutex_unlock(&work_lock);
                ret = k_msgq_get(&rctx->recv_queue, &frag, timeout);
                k_mutex_lock(&work_lock, K_FOREVER);
                if (ret != 0) {
                    break;
                }
            }
        }

        int rem_len = *(int *)net_buf_user_data(frag);
        LOG_DBG("Remaining length %d, enqueued %d", rem_len, k_msgq_num_used_get(&rctx->recv_queue));
        int len = MIN((int)frag->len, (int)size - pos);
        memcpy(buf, frag->data, len);
        pos += len;
        buf += len;
        if (len < (int)frag->len) {
            /* the rest of this piece is for the next call */
            net_buf_pull(frag, len);
            actx->partial = frag;
            break;
        }
        frag_free(frag);
        if (rem_len == 0) {
            complete = true;
            break;
        }
        if ((int)size - pos < (int)(CAN_MAX_DLEN - 1) && rem_len > (int)(CAN_MAX_DLEN - 1)) {
            LOG_DBG("Buffer full; returning");
            break;
        }
    }

    rctx->pending = false;
    if (complete) {
        free_recv_await_ctx(ctx, actx);
        ret = pos;
    }
    else if (pos > 0) {
        /* the rest, or the error that ended it, is for the next call */
        ret = pos;
    }
    else if (rctx->error != 0) {
        LOG_DBG("Error %d occurred", rctx->error);
        ret = rctx->error;
        free_recv_await_ctx(ctx, actx);
    }
    else {
        LOG_DBG("Timed out waiting on more packets");
        free_recv_await_ctx(ctx, actx);
        ret = ISOTP_RECV_TIMEOUT;
    }

    k_mutex_unlock(&work_lock);
    return ret;
}
#endif /* CONFIG_ISOTP_FAST_BLOCKING_RECEIVE */

int isotp_fast_send(struct isotp_fast_ctx *ctx, const uint8_t *data, size_t len,
                    const struct isotp_fast_addr target_addr, void *cb_arg)
{
    if (len <= (CAN_MAX_DLEN - ISOTP_FAST_SF_LEN_BYTE)) {
        struct can_frame frame;
        int index = 0;
        prepare_frame(&frame, ctx, target_addr, &index);
#ifdef CONFIG_CAN_FD_MODE
        if (len > ISOTP_4BIT_SF_MAX_CAN_DL - 1) {
            frame.data[index++] = ISOTP_PCI_TYPE_SF;
            frame.data[index++] = (uint8_t)len;
        }
        else {
            frame.data[index++] = ISOTP_PCI_TYPE_SF | (uint8_t)len;
        }
#else
        frame.data[index++] = (uint8_t)len;
#endif
        frame.dlc = can_bytes_to_dlc(len + index);
        memcpy(&frame.data[index], data, len);
        /* The lock is held from the search of the list until the transfer is on it, or has
         * the frame to its name: another thread can then neither add one for the same
         * address nor see this one end in between. */
        k_mutex_lock(&send_lists_lock, K_FOREVER);
        struct isotp_fast_send_ctx *context = find_send_ctx(ctx, target_addr);
        bool fresh = context == NULL;
        if (fresh) {
            context = new_send_ctx(ctx, target_addr);
            if (context == NULL) {
                k_mutex_unlock(&send_lists_lock);
                return ISOTP_NO_NET_BUF_LEFT;
            }
            /* finished by the state machine once the sender has reported on the frame */
            context->state = ISOTP_TX_WAIT_BACKLOG;
            context->cb_arg = cb_arg;
            sys_slist_append(&ctx->isotp_send_ctx_list, &context->node);
        }
        /* else the frame goes out with the transfer in progress, which is reported as before */
        atomic_inc(&context->pending_cb);
        k_mutex_unlock(&send_lists_lock);
        int ret = can_sender_submit(ctx->can_dev, &frame, send_can_tx_callback, context);
        if (ret != 0) {
            /* No report will come for the frame, so it is taken off the transfer here, with
             * the state machine kept out: the transfer may be one in progress, or have had
             * a frame added by another thread. */
            k_mutex_lock(&work_lock, K_FOREVER);
            if (atomic_dec(&context->pending_cb) == 1) {
                if (atomic_cas(&context->retired, 1, 0)) {
                    /* over already, and kept for this frame only */
                    release_send_ctx(context);
                }
                else if (fresh) {
                    context->state = ISOTP_TX_STATE_RESET;
                    free_send_ctx(context);
                }
                else {
                    /* it may be waiting for its frames to be reported on */
                    set_send_work_pending(context);
                }
            }
            k_mutex_unlock(&work_lock);
        }
        return ret;
    }
    else {
        if (len > ISOTP_FAST_MAX_LEN) {
            return ISOTP_N_BUFFER_OVERFLW;
        }
        k_mutex_lock(&send_lists_lock, K_FOREVER);
        if (find_send_ctx(ctx, target_addr) != NULL) {
            k_mutex_unlock(&send_lists_lock);
            return -EBUSY;
        }
        struct isotp_fast_send_ctx *context = new_send_ctx(ctx, target_addr);
        if (context == NULL) {
            k_mutex_unlock(&send_lists_lock);
            return ISOTP_NO_NET_BUF_LEFT;
        }
        context->data = data;
        context->rem_len = len;
        context->cb_arg = cb_arg;
        /* complete before the ISO-TP thread can find it */
        sys_slist_append(&ctx->isotp_send_ctx_list, &context->node);
        k_mutex_unlock(&send_lists_lock);

        set_send_work_pending(context);
    }
    return ISOTP_N_OK;
}

#ifdef CONFIG_ISOTP_FAST_FIXED_ADDRESSING
int isotp_fast_send_fixed(struct isotp_fast_ctx *ctx, const uint8_t *data, size_t len,
                          const uint8_t target_addr, void *cb_arg)
{
    struct isotp_fast_addr rx_addr = ctx->rx_addr;
    rx_addr.ext_id &= target_addr;
    struct isotp_fast_addr tx_addr = isotp_fast_get_tx_addr_fixed(&rx_addr);
    return isotp_fast_send(ctx, data, len, tx_addr, cb_arg);
}

struct isotp_fast_addr isotp_fast_get_tx_addr_fixed(const struct isotp_fast_addr *addr)
{
    /* swap source address (SA) and target address (TA) */
    uint8_t sa_new = (addr->ext_id & ISOTP_FIXED_ADDR_TA_MASK) >> ISOTP_FIXED_ADDR_TA_POS;
    uint8_t ta_new = (addr->ext_id & ISOTP_FIXED_ADDR_SA_MASK) >> ISOTP_FIXED_ADDR_SA_POS;

    return (struct isotp_fast_addr){
        .ext_id = (addr->ext_id & ISOTP_FIXED_ADDR_PRIO_MASK) | (addr->ext_id & 0xFF0000)
                  | (sa_new << ISOTP_FIXED_ADDR_SA_POS) | (ta_new << ISOTP_FIXED_ADDR_TA_POS),
    };
}
#endif
