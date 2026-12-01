/*
 * Copyright (c) 2024 Brill Power.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "thingset++/can/zephyr/ThingSetZephyrCanClientTransport.hpp"
#include "thingset++/internal/logging.hpp"
#include "can_kernel_objects.h"

namespace ThingSet::Can::Zephyr {

/* Which of the semaphores on which client transports wait for their response (see
 * thingset_can_response_sems) are taken */
static std::atomic<bool> responseSemaphoreUsed[ARRAY_SIZE(thingset_can_response_sems)];

bool ThingSetZephyrCanClientTransport::ResponseSemaphore::acquire()
{
    if (semaphore != nullptr) {
        return true;
    }
    for (size_t i = 0; i < ARRAY_SIZE(thingset_can_response_sems); i++) {
        bool expected = false;
        if (responseSemaphoreUsed[i].compare_exchange_strong(expected, true)) {
            semaphore = &thingset_can_response_sems[i];
            return true;
        }
    }
    return false;
}

ThingSetZephyrCanClientTransport::ResponseSemaphore::~ResponseSemaphore()
{
    if (semaphore != nullptr) {
        responseSemaphoreUsed[semaphore - thingset_can_response_sems] = false;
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
