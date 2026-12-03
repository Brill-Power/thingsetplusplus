/*
 * Copyright (c) 2024 Brill Power.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "thingset++/can/zephyr/ThingSetZephyrCanClientTransport.hpp"
#include "thingset++/internal/logging.hpp"

namespace ThingSet::Can::Zephyr {

/* The semaphores on which client transports wait for their response. A transport needs
 * an ISO-TP binding to be of any use, so there are as many as there can be bindings. */
static k_sem responseSemaphores[CONFIG_ISOTP_FAST_MAX_BINDINGS];
static std::atomic<bool> responseSemaphoreUsed[CONFIG_ISOTP_FAST_MAX_BINDINGS];

bool ThingSetZephyrCanClientTransport::ResponseSemaphore::acquire()
{
    if (semaphore != nullptr) {
        return true;
    }
    for (size_t i = 0; i < ARRAY_SIZE(responseSemaphores); i++) {
        bool expected = false;
        if (responseSemaphoreUsed[i].compare_exchange_strong(expected, true)) {
            semaphore = &responseSemaphores[i];
            k_sem_init(semaphore, 0, 1);
            return true;
        }
    }
    return false;
}

ThingSetZephyrCanClientTransport::ResponseSemaphore::~ResponseSemaphore()
{
    if (semaphore != nullptr) {
        responseSemaphoreUsed[semaphore - responseSemaphores] = false;
    }
}

bool ThingSetZephyrCanClientTransport::connect()
{
    if (!_responseArrived.acquire()) {
        LOG_ERROR("No semaphore left for a client transport");
        return false;
    }
    _responsePending = false;
    k_sem_reset(_responseArrived.semaphore);

    /* called by the ISO-TP thread */
    return _requestResponseContext.bind(_targetNodeAddress, [&](const CanID &sender, uint8_t *rxBuffer, size_t rxSize, uint8_t *, size_t)
    {
        if (rxSize > sizeof(_response.buffer)) {
            // context rx buffer larger than CONFIG_THINGSET_PLUS_PLUS_CAN_CLIENT_RX_BUFFER_SIZE
            return -ENOMEM;
        }
        if (_responsePending.exchange(true)) {
            /* the response before has not been read yet */
            return -EAGAIN;
        }
        memcpy(_response.buffer, rxBuffer, rxSize);
        _response.length = rxSize;
        k_sem_give(_responseArrived.semaphore);
        return 0;
    });
}

int ThingSetZephyrCanClientTransport::read(uint8_t *buffer, size_t len)
{
    if (_responseArrived.semaphore == nullptr) {
        return -ENOTCONN;
    }
    int result = k_sem_take(_responseArrived.semaphore, K_SECONDS(1));
    if (result == 0)
    {
        size_t length = _response.length;
        if (length <= len) {
            memcpy(buffer, _response.buffer, length);
        }
        _responsePending = false;
        return length <= len ? (int)length : -ENOMEM;
    }
    return result;
}

bool ThingSetZephyrCanClientTransport::write(uint8_t *buffer, size_t len)
{
    return _requestResponseContext.send(_targetNodeAddress, buffer, len);
}

} // namespace ThingSet::Can::Zephyr
