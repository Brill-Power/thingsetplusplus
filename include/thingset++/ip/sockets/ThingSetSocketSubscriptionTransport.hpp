/*
 * Copyright (c) 2025 Brill Power.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#pragma once

#include "thingset++/ip/sockets/SocketEndpoint.hpp"
#include "thingset++/ThingSetSubscriptionTransport.hpp"
#include <atomic>
#include <cstdint>
#include <cstdio>
#ifdef __ZEPHYR__
#include "thingset++/internal/zephyr_net.hpp"
#else
#include <thread>
#endif // __ZEPHYR__

#ifdef __ZEPHYR__
namespace ThingSet::Ip::Sockets {
class ThingSetSocketSubscriptionTransport;
}
// see thingset_ip_access.hpp
int thingset_ip_grant_access(ThingSet::Ip::Sockets::ThingSetSocketSubscriptionTransport &transport, k_tid_t thread);
#endif // __ZEPHYR__

namespace ThingSet::Ip::Sockets {

/// @brief Subscription transport for sockets.
class _ThingSetSocketSubscriptionTransport : public ThingSetMultiFrameSubscriptionTransport<SocketEndpoint>
{
private:
    sockaddr_in _listenAddress;
    int _listenSocketHandle;
    std::function<void(const SocketEndpoint &, ThingSetBinaryDecoder &)> _callback;

protected:
    /// Cleared to make the listener thread exit; it checks this between polls
    std::atomic<bool> _runListener;

    _ThingSetSocketSubscriptionTransport();
    ~_ThingSetSocketSubscriptionTransport();

    bool subscribe(std::function<void(const SocketEndpoint &, ThingSetBinaryDecoder &)> callback) override;

    void runListener();
    /// @brief Whether the thread can be started, which is asked before anything is
    /// done that cannot be undone if it cannot.
    virtual bool mayStartThread()
    {
        return true;
    }
    /// @return True if the thread was started.
    virtual bool startThread() = 0;

#ifdef __ZEPHYR__
    // in brackets, or it reads as a function of a type called int::...
    friend int(::thingset_ip_grant_access)(ThingSet::Ip::Sockets::ThingSetSocketSubscriptionTransport &transport,
                                           k_tid_t thread);
#endif // __ZEPHYR__
};

class ThingSetSocketSubscriptionTransport : public _ThingSetSocketSubscriptionTransport
{
#ifdef __ZEPHYR__
private:
    k_tid_t _listenerThreadId;

    using _ThingSetSocketSubscriptionTransport::runListener;
    static void runListener(void *p1, void *, void *);

protected:
    bool mayStartThread() override;
    bool startThread() override;
#else
private:
    std::thread _listenerThread;

public:
    ~ThingSetSocketSubscriptionTransport();

protected:
    bool startThread() override;
#endif // __ZEPHYR__
};

} // namespace ThingSet::Ip::Sockets