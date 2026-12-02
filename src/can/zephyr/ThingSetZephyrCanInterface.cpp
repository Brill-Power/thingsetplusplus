/*
 * Copyright (c) 2024 Brill Power.
 * Copyright (c) The ThingSet Project Contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "thingset++/can/zephyr/ThingSetZephyrCanInterface.hpp"
#include "thingset++/Eui.hpp"
#include "thingset++/ThingSetStatus.hpp"
#include "thingset++/can/CanID.hpp"
#include "thingset++/can/zephyr/CanFrame.hpp"
#include "thingset++/internal/logging.hpp"
#include "can_kernel_objects.h"
#include <canbus/can_receiver.h>
#include <canbus/can_sender.h>
#include <chrono>
#include <string.h>
#include <zephyr/random/random.h>

namespace ThingSet::Can::Zephyr {

_ThingSetZephyrCanInterface::_ThingSetZephyrCanInterface(const device *const canDevice) : _canDevice(canDevice)
{
    _nodeAddress = CanID::broadcastAddress;
    _isBound = false;
}

const device *_ThingSetZephyrCanInterface::getDevice()
{
    return _canDevice;
}

ThingSetZephyrCanStubInterface::ThingSetZephyrCanStubInterface(const device *const canDevice)
    : _ThingSetZephyrCanInterface(canDevice)
{}

bool ThingSetZephyrCanStubInterface::bind(uint8_t nodeAddress)
{
    _nodeAddress = nodeAddress;
    _isBound = true;
    return true;
}

ThingSetZephyrCanInterface::ThingSetZephyrCanInterface(const device *const canDevice)
    : _ThingSetZephyrCanInterface(canDevice), _addressInUse(false), _claimFilterId(-1), _discoverFilterId(-1)
{}

ThingSetZephyrCanInterface::~ThingSetZephyrCanInterface()
{
    can_receiver_remove_filter(_discoverFilterId);
    can_receiver_remove_filter(_claimFilterId);
}

/* The handlers of received frames run in the receiver thread */
void ThingSetZephyrCanInterface::onAddressClaimReceived(const can_frame *frame, void *arg)
{
    ThingSetZephyrCanInterface *self = (ThingSetZephyrCanInterface *)arg;
    auto canId = CanID::create(frame->id);

    if (memcmp(frame->data, Eui::getArray().data(), Eui::getArray().size()) == 0) {
        return;
    }

    if (self->_nodeAddress == canId.getSource()) {
        self->_addressInUse = true;
    }

    if (self->_addressClaimCallback) {
        self->_addressClaimCallback(frame->data, canId.getSource());
    }
}

void ThingSetZephyrCanInterface::onAnyAddressDiscoverReceived(const can_frame *frame, void *arg)
{
    ThingSetZephyrCanInterface *self = (ThingSetZephyrCanInterface *)arg;
    auto canId = CanID::create(frame->id);
    if (self->_nodeAddress == canId.getTarget()) {
        /* received a discovery frame for an address we are already in the process of claiming */
        self->claimAddress(self->_nodeAddress);
    }
}

void ThingSetZephyrCanInterface::onAddressDiscoverReceived(const can_frame *, void *arg)
{
    ThingSetZephyrCanInterface *self = (ThingSetZephyrCanInterface *)arg;
    self->claimAddress(self->_nodeAddress);
}

/* Waits for another node to be heard claiming the address. There is no kernel object
 * to wait on (an interface cannot have one of its own; see can_kernel_objects.c), hence
 * the looking again every so often. */
bool ThingSetZephyrCanInterface::waitForAddressInUse(k_timeout_t timeout)
{
    const int64_t end = k_uptime_ticks() + timeout.ticks;
    while (!_addressInUse && k_uptime_ticks() < end) {
        k_sleep(K_MSEC(10));
    }
    return _addressInUse;
}

bool ThingSetZephyrCanInterface::claimAddress(uint8_t nodeAddress)
{
    LOG_INFO("Asserting claim to 0x%.2X", nodeAddress);
    CanFrame frame(CanID()
                       .setSource(nodeAddress)
                       .setTarget(CanID::broadcastAddress)
                       .setMessageType(MessageType::network)
                       .setMessagePriority(MessagePriority::networkManagement));
    frame.setFd(true);
    memcpy(frame.getData(), Eui::getArray().data(), Eui::getArray().size());
    frame.setLength(Eui::getArray().size());
    /* handed to the sender thread: whether and when it goes out is not waited for */
    return can_sender_submit(_canDevice, frame.getFrame(), nullptr, nullptr) == 0;
}

bool ThingSetZephyrCanInterface::claimAddress()
{
    if (!_isBound) {
        LOG_WARN("Cannot claim address: interface not bound to an address");
        return false;
    }
    return claimAddress(_nodeAddress);
}

int ThingSetZephyrCanInterface::addFilter(CanID &canId, void (*callback)(const can_frame *, void *))
{
    canId = canId.setMessageType(MessageType::network);
    can_filter filter = {
        .id = canId,
        .mask = canId.getMask(),
        .flags = CAN_FILTER_IDE
#ifdef CAN_FILTER_DATA
                 | CAN_FILTER_DATA
#endif
        ,
    };
    return can_receiver_add_filter(_canDevice, &filter, callback, this);
}

namespace {
struct MutexGuard
{
    k_mutex &_mutex;

    explicit MutexGuard(k_mutex &mutex) : _mutex(mutex)
    {
        k_mutex_lock(&_mutex, K_FOREVER);
    }

    ~MutexGuard()
    {
        k_mutex_unlock(&_mutex);
    }
};
} // namespace

bool ThingSetZephyrCanInterface::bind(uint8_t nodeAddress)
{
    /* one interface binds at a time */
    MutexGuard guard(thingset_can_bind_lock);

    if (_nodeAddress == CanID::broadcastAddress) {
        _nodeAddress = nodeAddress;
        LOG_INFO("Starting address claim for CAN interface %s", _canDevice->name);

        can_set_mode(_canDevice, can_get_mode(_canDevice) | CAN_MODE_FD);
        can_start(_canDevice);

        _claimFilterId = addFilter(CanID().setTarget(CanID::broadcastAddress).setBridge(0), onAddressClaimReceived);
        int anyDiscoverFilterId = addFilter(CanID().setSource(CanID::anonymousAddress), onAnyAddressDiscoverReceived);

        /* Gives back what has been taken, so that bind can be called again */
        auto abandon = [&](const char *what, int error) {
            LOG_ERROR("Failed to %s: %d", what, error);
            can_receiver_remove_filter(_claimFilterId);
            can_receiver_remove_filter(anyDiscoverFilterId);
            _claimFilterId = -1;
            _nodeAddress = CanID::broadcastAddress;
            return false;
        };
        /* Without the filters the claims of other nodes would go unheard, and an address
         * that one of them holds be claimed all the same. There may be none left to be
         * had; or the thread of the receiver cannot be started by this thread (see
         * thingset_can_access.h). */
        if (_claimFilterId < 0 || anyDiscoverFilterId < 0) {
            return abandon("add address claim filters", _claimFilterId < 0 ? _claimFilterId : anyDiscoverFilterId);
        }

        CanFrame txFrame;
        while (1) {
            _addressInUse = false;

            /* send out address discovery frame */
            uint8_t rand = sys_rand32_get() & 0xFF;
            txFrame.setId(CanID()
                              .setMessageType(MessageType::network)
                              .setMessagePriority(MessagePriority::networkManagement)
                              .setRandomElement(rand)
                              .setTarget(_nodeAddress)
                              .setSource(CanID::anonymousAddress))
                   .setFd(true);
            int err = can_sender_submit(_canDevice, txFrame.getFrame(), nullptr, nullptr);
            if (err == -EPERM) {
                /* the thread of the sender cannot be started by this thread: trying again
                 * does not help */
                return abandon("send address discovery frame", err);
            }
            if (err != 0) {
                k_sleep(K_MSEC(100));
                continue;
            }

            if (waitForAddressInUse(K_MSEC(500))) {
                /* try again with new random node_addr between 0x01 and 0xFD */
                uint8_t oldNodeAddress = _nodeAddress;
                _nodeAddress = CanID::minAddress + sys_rand32_get() % ((CanID::maxAddress + 1) - CanID::minAddress);
                LOG_WARN("Node addr 0x%.2X already in use, trying 0x%.2X", oldNodeAddress, _nodeAddress);
                k_sleep(K_MSEC(100));
            }
            else {
                can_bus_err_cnt err_cnt_before;
                can_get_state(_canDevice, NULL, &err_cnt_before);

                if (!claimAddress(_nodeAddress)) {
                    k_sleep(K_MSEC(100));
                    continue;
                }

                can_bus_err_cnt err_cnt_after;
                can_get_state(_canDevice, NULL, &err_cnt_after);

                if (err_cnt_after.tx_err_cnt <= err_cnt_before.tx_err_cnt) {
                    break;
                }

                /* Continue the loop in the very unlikely case of a collision because two nodes with
                 * different EUI-64 tried to claim the same node address at exactly the same time.
                 */
            }
        }

        can_receiver_remove_filter(anyDiscoverFilterId);
        anyDiscoverFilterId = -1;

        _discoverFilterId =
            addFilter(CanID().setSource(CanID::anonymousAddress).setTarget(_nodeAddress), onAddressDiscoverReceived);
        if (_discoverFilterId < 0) {
            /* the address has been claimed, but cannot be defended */
            int error = _discoverFilterId;
            _discoverFilterId = -1;
            return abandon("add address discovery filter", error);
        }

        LOG_INFO("CAN device %s bound to address 0x%x", _canDevice->name, _nodeAddress);
        _isBound = true;
    }

    return _isBound;
}

} // namespace ThingSet::Can::Zephyr