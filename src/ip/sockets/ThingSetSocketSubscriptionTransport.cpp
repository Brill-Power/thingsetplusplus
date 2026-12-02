/*
 * Copyright (c) 2025 Brill Power.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "thingset++/ip/sockets/ThingSetSocketSubscriptionTransport.hpp"
#include "thingset++/ip/StreamingUdpThingSetBinaryDecoder.hpp"
#include "thingset++/ip/sockets/ZephyrStubs.h"
#include "thingset++/ThingSetStatus.hpp"
#include <map>
#ifdef __ZEPHYR__
#include <assert.h>
#include <zephyr/kernel.h>
#include <zephyr/posix/poll.h>
#include "thingset++/internal/ip/ip_access.h"
#include "thingset++/internal/ip/ip_kernel_objects.h"
#include "thingset++/internal/zephyr/transport_thread.h"
#else
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#define __ASSERT(test, fmt, ...) { if (!(test)) { throw std::invalid_argument(fmt); } }
#endif // __ZEPHYR__

namespace ThingSet::Ip::Sockets {

_ThingSetSocketSubscriptionTransport::_ThingSetSocketSubscriptionTransport() : _listenSocketHandle(-1), _runListener(true)
{
    _listenAddress.sin_addr.s_addr = 0x0;
    _listenAddress.sin_family = AF_INET;
    _listenAddress.sin_port = htons(9002);

    _listenSocketHandle = socket(_listenAddress.sin_family, SOCK_DGRAM, IPPROTO_UDP);
    __ASSERT(_listenSocketHandle >= 0, "Failed to create UDP socket: %d", errno);

    int optionValue = 1;
    int ret = setsockopt(_listenSocketHandle, SOL_SOCKET, SO_REUSEADDR, &optionValue, sizeof(optionValue));
    __ASSERT(ret == 0, "Failed to configure listen socket: %d", errno);
}

_ThingSetSocketSubscriptionTransport::~_ThingSetSocketSubscriptionTransport()
{
    close(_listenSocketHandle);
    _listenSocketHandle = -1;
}

bool _ThingSetSocketSubscriptionTransport::subscribe(std::function<void(const SocketEndpoint &, ThingSetBinaryDecoder &)> callback)
{
    // a socket that has been bound stays bound: it is not to be bound for a thread that
    // will not be there
    if (!mayStartThread()) {
        return false;
    }

    int ret = bind(_listenSocketHandle, (sockaddr *)&_listenAddress, sizeof(_listenAddress));

    if (ret) {
        return false;
    }

    _callback = callback;
    return startThread();
}

void _ThingSetSocketSubscriptionTransport::runListener()
{
    SenderDecoders<decltype(_listenAddress.sin_addr.s_addr), StreamingUdpThingSetBinaryDecoder> decodersBySender;
    pollfd listenPoll {};
    listenPoll.fd = _listenSocketHandle;
    listenPoll.events = POLLIN;
    while (_runListener) {
        // time out regularly so that a request to stop is noticed
        if (poll(&listenPoll, 1, 10) <= 0) {
            continue;
        }
        SocketEndpoint sourceAddress;
        socklen_t sourceAddressSize = sizeof(sourceAddress);
        Frame frame;
        ssize_t received = recvfrom(_listenSocketHandle, frame.buffer, THINGSET_STREAMING_MSG_SIZE, 0, (sockaddr *)&sourceAddress, &sourceAddressSize);
        if (received <= 0) {
            continue;
        }
        frame.length = received;
        SubscriptionListener::handle(frame, sourceAddress, sourceAddress.sin_addr.s_addr, decodersBySender, _callback);
    }
}

#ifdef __ZEPHYR__
void ThingSetSocketSubscriptionTransport::runListener(void *p1, void *, void *)
{
    ThingSetSocketSubscriptionTransport *transport = static_cast<ThingSetSocketSubscriptionTransport *>(p1);
    transport->runListener();
}

#define SUBSCRIPTION_THREAD_NAME "thingset_ip_subscription"

bool ThingSetSocketSubscriptionTransport::mayStartThread()
{
    return thingset_thread_may_start(THINGSET_IP_SUBSCRIPTION_THREAD_PRIORITY, SUBSCRIPTION_THREAD_NAME);
}

bool ThingSetSocketSubscriptionTransport::startThread()
{
    /* Started by a user thread, it is a user thread: see thingset_ip_access.hpp */
    if (thingset_thread_start(&thingset_ip_subscription_thread, thingset_ip_subscription_stack,
                              K_THREAD_STACK_SIZEOF(thingset_ip_subscription_stack), runListener, this,
                              THINGSET_IP_SUBSCRIPTION_THREAD_PRIORITY, SUBSCRIPTION_THREAD_NAME)
        != 0) {
        return false;
    }
    _listenerThreadId = &thingset_ip_subscription_thread;
    return true;
}
#else
ThingSetSocketSubscriptionTransport::~ThingSetSocketSubscriptionTransport()
{
    // stop and join before the base class closes the socket the thread is reading
    _runListener = false;
    if (_listenerThread.joinable()) {
        _listenerThread.join();
    }
}

bool ThingSetSocketSubscriptionTransport::startThread()
{
    _listenerThread = std::thread([&]()
    {
        runListener();
    });
    return true;
}
#endif // __ZEPHYR__

} // namespace ThingSet::Ip::Sockets

#ifdef __ZEPHYR__
int thingset_ip_grant_access(ThingSet::Ip::Sockets::ThingSetSocketSubscriptionTransport &transport, k_tid_t thread)
{
    const int sockets[] = { transport._listenSocketHandle };
    return thingset_ip_grant_sockets(thread, sockets, ARRAY_SIZE(sockets));
}
#endif // __ZEPHYR__
