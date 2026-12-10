/*
 * Copyright (c) 2024 Brill Power.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#pragma once

#include <atomic>
#include "thingset++/can/zephyr/ThingSetZephyrCanInterface.hpp"
#include "thingset++/can/zephyr/ThingSetZephyrCanRequestResponseContext.hpp"
#include "thingset++/can/ThingSetCanClientTransport.hpp"

namespace ThingSet::Can::Zephyr {

class ThingSetZephyrCanClientTransport : public ThingSetCanClientTransport
{
private:
    /// @brief Semaphore to wait for a response on. From a pool: user mode needs kernel
    /// objects to be static.
    struct ResponseSemaphore
    {
        k_sem *semaphore = nullptr;
        bool acquire();
        ~ResponseSemaphore();
    };
    struct ResponseMessage
    {
        char buffer[CONFIG_THINGSET_PLUS_PLUS_CAN_CLIENT_RX_BUFFER_SIZE];
        size_t length;
    };

    /* _responseArrived is declared before the context so that it is destroyed after it */
    ResponseSemaphore _responseArrived;
    ThingSetZephyrCanRequestResponseContext _requestResponseContext;
    ResponseMessage _response;
    std::atomic<bool> _responsePending;

public:
    ThingSetZephyrCanClientTransport(ThingSetZephyrCanClientTransport &&) = delete;
    ThingSetZephyrCanClientTransport(const ThingSetZephyrCanClientTransport &) = delete;
    template <size_t RxSize, size_t TxSize>
    ThingSetZephyrCanClientTransport(ThingSetZephyrCanInterface &zephyrCanInterface, uint8_t targetNodeAddress,
                                     std::array<uint8_t, RxSize> &rxStorage, std::array<uint8_t, TxSize> &txStorage)
        : ThingSetCanClientTransport(targetNodeAddress),
          _requestResponseContext(zephyrCanInterface, rxStorage, txStorage), _responsePending(false)
    {}

    bool connect() override;

    int read(uint8_t *buffer, size_t len) override;
    bool write(uint8_t *buffer, size_t len) override;
};

} // namespace ThingSet::Can::Zephyr