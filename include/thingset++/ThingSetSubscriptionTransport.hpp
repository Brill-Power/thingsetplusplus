/*
 * Copyright (c) 2025 Brill Power.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <map>
#include <new>
#include "thingset++/Streaming.hpp"
#include "thingset++/ThingSetBinaryDecoder.hpp"
#include "thingset++/ThingSetStatus.hpp"
#include "thingset++/internal/logging.hpp"

namespace ThingSet {

/// @brief Decoders of a subscription, one per sender. Unlike a standard container, it
/// reports that there is no memory for another decoder instead of ending the program.
///
/// On Zephyr the decoders come from a pool of
/// CONFIG_THINGSET_PLUS_PLUS_SUBSCRIPTION_MAX_SENDERS, which all the subscriptions of one
/// transport share. Elsewhere they come from malloc().
template <typename Key, typename Decoder>
class SenderDecoders
{
private:
    struct Entry
    {
        Entry *next;
        Key key;
        Decoder decoder;
    };

#ifdef CONFIG_THINGSET_PLUS_PLUS_SUBSCRIPTION_MAX_SENDERS
    struct Slot
    {
        std::atomic<bool> used;
        alignas(Entry) unsigned char memory[sizeof(Entry)];
    };

    static constinit inline Slot slots[CONFIG_THINGSET_PLUS_PLUS_SUBSCRIPTION_MAX_SENDERS] {};

    static void *allocate()
    {
        for (Slot &slot : slots) {
            bool expected = false;
            if (slot.used.compare_exchange_strong(expected, true)) {
                return slot.memory;
            }
        }
        return nullptr;
    }

    static void release(void *memory)
    {
        for (Slot &slot : slots) {
            if (slot.memory == memory) {
                slot.used = false;
                return;
            }
        }
    }
#else
    static_assert(alignof(Entry) <= alignof(std::max_align_t), "malloc() does not align enough for this");

    /* operator new does not return when out of memory */
    static void *allocate()
    {
        return malloc(sizeof(Entry));
    }

    static void release(void *memory)
    {
        free(memory);
    }
#endif

    Entry *_first = nullptr;

public:
    SenderDecoders() = default;
    SenderDecoders(const SenderDecoders &) = delete;
    SenderDecoders &operator=(const SenderDecoders &) = delete;

    ~SenderDecoders()
    {
        while (_first != nullptr) {
            Entry *entry = _first;
            _first = entry->next;
            entry->~Entry();
            release(entry);
        }
    }

    /// @return The decoder of a sender, or null if it has none.
    Decoder *find(const Key &key)
    {
        for (Entry *entry = _first; entry != nullptr; entry = entry->next) {
            if (entry->key == key) {
                return &entry->decoder;
            }
        }
        return nullptr;
    }

    /// @brief Replaces the decoder of a sender with a new one.
    /// @return The decoder, or null if there is no memory for another sender.
    Decoder *renew(const Key &key)
    {
        Decoder *decoder = find(key);
        if (decoder != nullptr) {
            *decoder = Decoder();
            return decoder;
        }
        void *memory = allocate();
        if (memory == nullptr) {
            return nullptr;
        }
        _first = new (memory) Entry { _first, key, Decoder() };
        return &_first->decoder;
    }
};

/// @brief Interface for all client subscription transports.
/// @tparam Identifier Type of client identifier
template <typename Identifier>
class ThingSetSubscriptionTransport
{
public:
    /// @brief Subscribes for publications delivered via the transport's
    /// broadcast mechanism.
    /// @param callback A callback that is invoked when a published message
    /// is received.
    virtual bool subscribe(std::function<void(const Identifier &, ThingSetBinaryDecoder &)> callback) = 0;
};

/// @brief Interface for client subscription transports receiving multi-frame reports.
/// @tparam Identifier Type of client identifier
template <typename Identifier, typename T>
concept SubscriptionTransport = std::is_base_of_v<ThingSetSubscriptionTransport<Identifier>, T>;

template <typename Identifier>
class ThingSetMultiFrameSubscriptionTransport : public ThingSetSubscriptionTransport<Identifier>
{
protected:
    class SubscriptionListener
    {
    public:
        template <typename Decoder, typename Message, typename Key = Identifier, StreamingMessageType MessageType = Decoder::message_type>
        static bool handle(Message &frame, const Identifier &identifier, const Key &key, SenderDecoders<Key, Decoder> &decodersBySender, std::function<void(const Identifier &, ThingSetBinaryDecoder &)>& callback)
        {
            Decoder *decoder = nullptr;
            MessageType messageType = getMessageType(frame);
            if (messageType == MessageType::first || messageType == MessageType::single) {
                decoder = decodersBySender.renew(key);
                if (decoder == nullptr) {
                    LOG_ERROR("No memory to decode the reports of another sender");
                }
            } else {
                decoder = decodersBySender.find(key);
            }
            if (decoder && decoder->enqueue(std::move(frame))) {
                callback(identifier, *decoder);
            }
            return true;
        }

        /// @brief As above, but out of memory ends the program.
        template <typename Decoder, typename Message, typename Key = Identifier, StreamingMessageType MessageType = Decoder::message_type>
        static bool handle(Message &frame, const Identifier &identifier, const Key &key, std::map<Key, Decoder> &decodersBySender, std::function<void(const Identifier &, ThingSetBinaryDecoder &)>& callback)
        {
            Decoder *decoder = nullptr;
            MessageType messageType = getMessageType(frame);
            if (messageType == MessageType::first || messageType == MessageType::single) {
                // new report, so create a new decoder and add to map
                decodersBySender[key] = Decoder();
                decoder = &decodersBySender[key];
            } else {
                auto found = decodersBySender.find(key);
                if (found != decodersBySender.end()) {
                    decoder = &found->second;
                }
            }
            if (decoder && decoder->enqueue(std::move(frame))) {
                callback(identifier, *decoder);
            }
            return true;
        }
    };
};

} // namespace ThingSet