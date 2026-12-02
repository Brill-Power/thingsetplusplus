/*
 * Copyright (c) 2025 Brill Power.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#pragma once

#include "thingset++/can/ThingSetCanSubscriptionTransport.hpp"
#include "thingset++/can/zephyr/ThingSetZephyrCanInterface.hpp"
#include "thingset++/can/zephyr/CanFrame.hpp"
#include <canbus/can_listener.h>
#include "thingset++/internal/logging.hpp"
#include <functional>

namespace ThingSet::Can::Zephyr {

template <template<typename Frame> typename Base>
    requires std::is_base_of_v<_ThingSetCanSubscriptionTransport, Base<CanFrame>> && std::is_base_of_v<ThingSetSubscriptionTransport<CanID>, Base<CanFrame>>
class _ThingSetZephyrCanSubscriptionTransport : public Base<CanFrame>
{
protected:
    class _ZephyrCanSubscriptionListener
    {
    private:
        const device *const _canDevice;
        /// @brief Identifies the thread and the queue of frames, which are not members:
        /// see canbus/can_listener.h.
        int _listenerId;

    protected:
        std::function<void(const CanID &, ThingSetBinaryDecoder &)> _callback;

    public:
        _ZephyrCanSubscriptionListener(const device *const canDevice) : _canDevice(canDevice), _listenerId(-1)
        {}

        ~_ZephyrCanSubscriptionListener()
        {
            stop();
        }

        bool run(std::function<void(const CanID &, ThingSetBinaryDecoder &)> callback)
        {
            const CanID &canId = getCanIdForFilter();
            const can_filter canFilter = {
                .id = canId,
                .mask = canId.getMask(),
                .flags = CAN_FILTER_IDE,
            };
            _callback = callback;
            int result = can_listener_start(_canDevice, &canFilter, runListener, this);
            if (result < 0) {
                LOG_ERROR("Failed to start listening: %d", result);
                return false;
            }
            /* known here even if the thread has yet to run */
            _listenerId = result;
            return true;
        }

    protected:
        virtual void runListener() = 0;
        virtual const CanID &getCanIdForFilter() const = 0;

        /// @brief Waits for the next frame. For the listener's thread.
        /// @return False if there will be none: the listener is being stopped, and the
        /// thread is to return.
        bool nextFrame(can_frame &frame)
        {
            return can_listener_receive(_listenerId, &frame, K_FOREVER) == 0;
        }

        /// @brief Has the thread return, and waits for it. To be called by the
        /// destructor of a derived class, whose members the thread uses: they are
        /// gone by the time the destructor of this class is called.
        void stop()
        {
            can_listener_stop(_listenerId);
            _listenerId = -1;
        }

    private:
        static void runListener(int listenerId, void *userData)
        {
            auto self = (_ZephyrCanSubscriptionListener *)userData;
            self->_listenerId = listenerId;
            self->runListener();
        }
    };

    ThingSetZephyrCanInterface &_canInterface;

public:
    _ThingSetZephyrCanSubscriptionTransport(ThingSetZephyrCanInterface &canInterface) : _canInterface(canInterface)
    {}

protected:
    ThingSetCanInterface &getInterface() override
    {
        return _canInterface;
    }
};

class ThingSetZephyrCanSubscriptionTransport : public _ThingSetZephyrCanSubscriptionTransport<ThingSetCanSubscriptionTransport>
{
private:
    class ZephyrCanSubscriptionListener : public _ZephyrCanSubscriptionListener, public SubscriptionListener
    {
    public:
        ZephyrCanSubscriptionListener(const device *const canDevice);
        ~ZephyrCanSubscriptionListener();

    protected:
        void runListener() override;
        const CanID &getCanIdForFilter() const override;
    };

    ZephyrCanSubscriptionListener _listener;

public:
    ThingSetZephyrCanSubscriptionTransport(ThingSetZephyrCanInterface &canInterface);

    bool subscribe(std::function<void(const CanID &, ThingSetBinaryDecoder &)> callback) override;
};

class ThingSetZephyrCanControlSubscriptionTransport : public _ThingSetZephyrCanSubscriptionTransport<ThingSetCanControlSubscriptionTransport>
{
private:
    class ZephyrCanSubscriptionListener : public _ZephyrCanSubscriptionListener
    {
    public:
        ZephyrCanSubscriptionListener(const device *const canDevice);
        ~ZephyrCanSubscriptionListener();

    protected:
        void runListener() override;
        const CanID &getCanIdForFilter() const override;
    };

    ZephyrCanSubscriptionListener _listener;

public:
    ThingSetZephyrCanControlSubscriptionTransport(ThingSetZephyrCanInterface &canInterface);

    bool subscribe(std::function<void(const CanID &, ThingSetBinaryDecoder &)> callback) override;
};

} // namespace ThingSet::Can::Zephyr