/*
 * Copyright (c) 2025 Brill Power.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#pragma once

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

/// @brief The decoders of a subscription: one for each sender that it has heard from.
///
/// They come from the heap, as and when a sender is first heard, and the heap may have
/// nothing left to give. A container of the standard library ends the program when that
/// happens. This one says so instead, and the sender goes unheard until there is memory
/// for it.
/// @tparam Key Tells the senders apart.
/// @tparam Decoder The type of the decoders.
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
    static_assert(alignof(Entry) <= alignof(std::max_align_t), "malloc() does not align enough for this");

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
            free(entry);
        }
    }

    /// @brief Gets the decoder of a sender.
    /// @return The decoder, or null if the sender has none.
    Decoder *find(const Key &key)
    {
        for (Entry *entry = _first; entry != nullptr; entry = entry->next) {
            if (entry->key == key) {
                return &entry->decoder;
            }
        }
        return nullptr;
    }

    /// @brief Gives a sender a decoder in its initial state, in place of the one that it
    /// had, if any.
    /// @return The decoder, or null if there is no memory for one.
    Decoder *renew(const Key &key)
    {
        Decoder *decoder = find(key);
        if (decoder != nullptr) {
            *decoder = Decoder();
            return decoder;
        }
        /* not operator new, which does not return if there is no memory */
        void *memory = malloc(sizeof(Entry));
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
                // new report, so start with a new decoder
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

        /// @brief As above, with the decoders in a container of the standard library,
        /// which ends the program if there is no memory for another.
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