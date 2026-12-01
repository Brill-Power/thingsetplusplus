/*
 * Copyright (c) 2024 Brill Power.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#pragma once

#include "thingset++/can/ThingSetCanInterface.hpp"
#include <atomic>
#include <functional>
#include <zephyr/device.h>
#include <zephyr/drivers/can.h>

namespace ThingSet::Can::Zephyr {

class _ThingSetZephyrCanInterface : public ThingSetCanInterface
{
protected:
    const device *const _canDevice;

    _ThingSetZephyrCanInterface(const device *const canDevice);

public:
    const device *getDevice();
};

class ThingSetZephyrCanStubInterface : public _ThingSetZephyrCanInterface
{
public:
    ThingSetZephyrCanStubInterface(const device *const canDevice);

    using ThingSetCanInterface::bind;
    bool bind(uint8_t nodeAddress) override;
};

/// @brief Encapsulates a ThingSet CAN interface.
class ThingSetZephyrCanInterface : public _ThingSetZephyrCanInterface
{
private:
    /// @brief Set when another node is heard claiming the address that this one is after.
    std::atomic<bool> _addressInUse;
    int _claimFilterId;
    int _discoverFilterId;

public:
    ThingSetZephyrCanInterface(ThingSetZephyrCanInterface &&) = delete;
    ThingSetZephyrCanInterface(const ThingSetZephyrCanInterface &) = delete;
    ThingSetZephyrCanInterface(const device *const canDevice);
    ~ThingSetZephyrCanInterface();

    using ThingSetCanInterface::bind;
    bool bind(uint8_t nodeAddress) override;
    bool claimAddress();

private:
    static void onAddressDiscoverReceived(const can_frame *frame, void *arg);
    static void onAnyAddressDiscoverReceived(const can_frame *frame, void *arg);
    static void onAddressClaimReceived(const can_frame *frame, void *arg);
    int addFilter(CanID &canId, void (*callback)(const can_frame *, void *));
    bool claimAddress(uint8_t nodeAddress);
    bool waitForAddressInUse(k_timeout_t timeout);
};

} // namespace ThingSet::Can::Zephyr