/*
 * Copyright (c) 2025 Brill Power.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#pragma once

#include "thingset++/ip/ThingSetIpServerTransport.hpp"
#include "thingset++/ip/sockets/SocketEndpoint.hpp"
#include <atomic>
#include <cstdint>
#include <cstdio>
#ifdef __ZEPHYR__
#include <zephyr/kernel.h>
#include "thingset++/internal/zephyr_net.hpp"
#include <zephyr/posix/poll.h>
#else
#include <poll.h>
#include <thread>
#include <sys/socket.h>
#include <arpa/inet.h>
#endif // __ZEPHYR__

#ifdef __ZEPHYR__
// Use Zephyr Kconfig values
#define THINGSET_PLUS_PLUS_SOCKET_SERVER_TX_BUFFER_SIZE CONFIG_THINGSET_PLUS_PLUS_SOCKET_SERVER_TX_BUFFER_SIZE
#define THINGSET_PLUS_PLUS_SOCKET_SERVER_RX_BUFFER_SIZE CONFIG_THINGSET_PLUS_PLUS_SOCKET_SERVER_RX_BUFFER_SIZE
#define THINGSET_PLUS_PLUS_SOCKET_SERVER_REQUEST_TIMEOUT CONFIG_THINGSET_PLUS_PLUS_SOCKET_SERVER_REQUEST_TIMEOUT
#ifdef CONFIG_THINGSET_PLUS_PLUS_SOCKET_SERVER_KEEPALIVE
#define THINGSET_PLUS_PLUS_SOCKET_SERVER_KEEPALIVE 1
#define THINGSET_PLUS_PLUS_SOCKET_SERVER_KEEPALIVE_IDLE CONFIG_THINGSET_PLUS_PLUS_SOCKET_SERVER_KEEPALIVE_IDLE
#define THINGSET_PLUS_PLUS_SOCKET_SERVER_KEEPALIVE_INTERVAL CONFIG_THINGSET_PLUS_PLUS_SOCKET_SERVER_KEEPALIVE_INTERVAL
#define THINGSET_PLUS_PLUS_SOCKET_SERVER_KEEPALIVE_COUNT CONFIG_THINGSET_PLUS_PLUS_SOCKET_SERVER_KEEPALIVE_COUNT
#else
#define THINGSET_PLUS_PLUS_SOCKET_SERVER_KEEPALIVE 0
#endif
#else
// Use CMake-defined values (set by target_compile_definitions in CMakeLists.txt)
// If not building with CMake, fall back to defaults
#ifndef THINGSET_PLUS_PLUS_SOCKET_SERVER_TX_BUFFER_SIZE
#define THINGSET_PLUS_PLUS_SOCKET_SERVER_TX_BUFFER_SIZE 1024
#endif
#ifndef THINGSET_PLUS_PLUS_SOCKET_SERVER_RX_BUFFER_SIZE
#define THINGSET_PLUS_PLUS_SOCKET_SERVER_RX_BUFFER_SIZE 1024
#endif
// milliseconds for a request to arrive in full
#ifndef THINGSET_PLUS_PLUS_SOCKET_SERVER_REQUEST_TIMEOUT
#define THINGSET_PLUS_PLUS_SOCKET_SERVER_REQUEST_TIMEOUT 1000
#endif
#ifndef THINGSET_PLUS_PLUS_SOCKET_SERVER_KEEPALIVE
#define THINGSET_PLUS_PLUS_SOCKET_SERVER_KEEPALIVE 1
#endif
#ifndef THINGSET_PLUS_PLUS_SOCKET_SERVER_KEEPALIVE_IDLE
#define THINGSET_PLUS_PLUS_SOCKET_SERVER_KEEPALIVE_IDLE 10
#endif
#ifndef THINGSET_PLUS_PLUS_SOCKET_SERVER_KEEPALIVE_INTERVAL
#define THINGSET_PLUS_PLUS_SOCKET_SERVER_KEEPALIVE_INTERVAL 5
#endif
#ifndef THINGSET_PLUS_PLUS_SOCKET_SERVER_KEEPALIVE_COUNT
#define THINGSET_PLUS_PLUS_SOCKET_SERVER_KEEPALIVE_COUNT 3
#endif
#endif // #ifdef __ZEPHYR__

#define THINGSET_SERVER_MAX_CLIENTS 8

#ifdef __ZEPHYR__
namespace ThingSet::Ip::Sockets {
class ThingSetSocketServerTransport;
}
// see thingset_ip_access.hpp
int thingset_ip_grant_access(ThingSet::Ip::Sockets::ThingSetSocketServerTransport &transport, k_tid_t thread);
#endif // __ZEPHYR__

namespace ThingSet::Ip::Sockets {

/// @brief Server transport using POSIX sockets.
class _ThingSetSocketServerTransport : public ThingSetIpServerTransport<SocketEndpoint>
{
private:
    struct PollDescriptor : public pollfd
    {
    public:
        PollDescriptor();
    };

    /// Client slots, polled and modified by the handler thread only - poll() on Zephyr walks
    /// this array twice, so a slot changed mid-poll by another thread misreports readiness
    std::array<PollDescriptor, THINGSET_SERVER_MAX_CLIENTS> _socketDescriptors;

    /// Accepted sockets waiting for the handler (acceptor -> handler ring, one spare entry)
    std::array<int, THINGSET_SERVER_MAX_CLIENTS + 1> _pendingSockets;
    std::atomic<size_t> _pendingHead;
    std::atomic<size_t> _pendingTail;
    /// Clients holding or waiting for a slot - acceptor increments, handler decrements
    std::atomic<int> _clientCount;

    sockaddr_in _publishAddress;
    sockaddr_in _listenAddress;
    sockaddr_in _broadcastAddress;
    int _publishSocketHandle;
    int _listenSocketHandle;
    std::function<int(const SocketEndpoint &, uint8_t *, size_t, uint8_t *, size_t)> _callback;
    uint8_t _rxBuf[THINGSET_PLUS_PLUS_SOCKET_SERVER_RX_BUFFER_SIZE];
    uint8_t _txBuf[THINGSET_PLUS_PLUS_SOCKET_SERVER_TX_BUFFER_SIZE];

protected:
    bool _runHandler;
    bool _runAcceptor;

    _ThingSetSocketServerTransport(const std::pair<in_addr, in_addr> &ipAddressAndSubnet);

public:
    ~_ThingSetSocketServerTransport();

    bool listen(std::function<int(const SocketEndpoint &, uint8_t *, size_t, uint8_t *, size_t)> callback) override;
    bool publish(uint8_t *buffer, size_t len) override;

private:
    /// Acceptor side - queue a freshly accepted socket for the handler
    bool enqueuePendingSocket(int sock);
    /// Handler side - move queued sockets into free slots
    void adoptPendingSockets();
    /// Handler side - reads what is still to come of a request, of which TCP delivers as
    /// much at a time as it pleases. Takes the number of bytes that have been read and
    /// returns the number there are once the request is whole, or zero if it will not
    /// be: it did not arrive in time, it is too long, or the client has gone.
    size_t receiveRest(int sock, size_t length);
    /// Handler side - tells a client why its request is not handled
    void refuse(int sock, uint8_t status);
    void releaseSlot(size_t slot);

protected:
    /// @brief Whether the threads can be started. listen() checks this before it binds
    /// the sockets, because a bound socket cannot be unbound.
    virtual bool canStartThreads()
    {
        return true;
    }
    /// @return True if the threads were started.
    virtual bool startThreads() = 0;
    /// @brief Called by the acceptor thread for a socket that it has accepted, before it
    /// leaves the socket to the handler thread.
    virtual void shareWithHandler(int)
    {}
    void runAcceptor();
    void runHandler();

#ifdef __ZEPHYR__
    // in brackets, or it reads as a function of a type called int::...
    friend int(::thingset_ip_grant_access)(ThingSet::Ip::Sockets::ThingSetSocketServerTransport &transport,
                                           k_tid_t thread);
#endif // __ZEPHYR__
};

class ThingSetSocketServerTransport : public _ThingSetSocketServerTransport
{
#ifdef __ZEPHYR__
private:
    k_tid_t _acceptorThreadId;
    k_tid_t _handlerThreadId;

public:
    ThingSetSocketServerTransport();
    ThingSetSocketServerTransport(net_if *iface);

protected:
    bool canStartThreads() override;
    bool startThreads() override;
    void shareWithHandler(int sock) override;

private:
    // TODO: consider https://stackoverflow.com/questions/51451843/creating-a-template-to-wrap-c-member-functions-and-expose-as-c-callbacks
    using _ThingSetSocketServerTransport::runAcceptor;
    using _ThingSetSocketServerTransport::runHandler;
    static void runAcceptor(void *p1, void *, void *);
    static void runHandler(void *p1, void *, void *);
#else
private:
    std::thread _acceptorThread;
    std::thread _handlerThread;

public:
    ThingSetSocketServerTransport();
    ThingSetSocketServerTransport(const std::string &interface);
    ~ThingSetSocketServerTransport();

protected:
    bool startThreads() override;
    #endif // __ZEPHYR__
};

} // namespace ThingSet::Ip::Sockets
