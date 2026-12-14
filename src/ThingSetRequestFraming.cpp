/*
 * Copyright (c) 2026 Brill Power.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "thingset++/ThingSetBinaryDecoder.hpp"
#include "thingset++/ThingSetStatus.hpp"
#include "thingset++/internal/RequestFraming.hpp"

namespace ThingSet {

enum struct Skip
{
    done,
    truncated,
    malformed,
};

/// Deeper than the decoder goes, so that a request nested too deep gets its error from
/// the decoder.
static const size_t MaxDepth = BINARY_DECODER_DEFAULT_MAX_DEPTH + 4;

/// Item count of a list or map of indefinite length
static const uint64_t Indefinite = UINT64_MAX;

static const uint8_t Break = 0xff;

/// @brief Passes over one CBOR data item and all that is nested in it. The decoder's
/// skip() is not used because it calls itself for each level of nesting, without a
/// limit. This one is iterative, so its stack use does not depend on what a client sends.
static Skip skipItem(const uint8_t *&position, const uint8_t *end)
{
    // items still to come at each level of nesting
    uint64_t pending[MaxDepth];
    size_t depth = 0;
    pending[0] = 1;

    const uint8_t *p = position;
    for (;;) {
        while (pending[depth] == 0) {
            if (depth == 0) {
                position = p;
                return Skip::done;
            }
            depth--;
        }
        if (p == end) {
            return Skip::truncated;
        }

        const uint8_t initial = *p++;
        if (initial == Break) {
            if (pending[depth] != Indefinite) {
                return Skip::malformed;
            }
            depth--;
            continue;
        }
        if (pending[depth] != Indefinite) {
            pending[depth]--;
        }

        const uint8_t majorType = initial >> 5;
        const uint8_t additional = initial & 0x1f;
        bool indefinite = false;
        uint64_t argument = additional;
        if (additional >= 24 && additional <= 27) {
            const size_t bytes = (size_t)1 << (additional - 24);
            if ((size_t)(end - p) < bytes) {
                return Skip::truncated;
            }
            argument = 0;
            for (size_t i = 0; i < bytes; i++) {
                argument = (argument << 8) | *p++;
            }
        }
        else if (additional == 31) {
            indefinite = true;
        }
        else if (additional > 27) {
            return Skip::malformed;
        }

        uint64_t nested = 0;
        switch (majorType) {
            case 0: // unsigned integer
            case 1: // negative integer
            case 7: // simple value or floating-point number
                if (indefinite) {
                    return Skip::malformed;
                }
                break;
            case 2: // byte string
            case 3: // text string
                if (indefinite) {
                    // made up of strings of definite length, up to a break
                    nested = Indefinite;
                }
                else if (argument > (uint64_t)(end - p)) {
                    return Skip::truncated;
                }
                else {
                    p += argument;
                }
                break;
            case 4: // list
                if (argument == Indefinite) {
                    return Skip::malformed;
                }
                nested = indefinite ? Indefinite : argument;
                break;
            case 5: // map
                if (argument > (Indefinite - 1) / 2) {
                    return Skip::malformed;
                }
                nested = indefinite ? Indefinite : 2 * argument;
                break;
            default: // 6, a tag: one more item belongs to this one
                if (indefinite) {
                    return Skip::malformed;
                }
                if (pending[depth] != Indefinite) {
                    pending[depth]++;
                }
                break;
        }

        if (nested != 0) {
            if (depth + 1 == MaxDepth) {
                return Skip::malformed;
            }
            pending[++depth] = nested;
        }
    }
}

RequestExtent getBinaryRequestExtent(const uint8_t *request, size_t length)
{
    const uint8_t *position = request;
    const uint8_t *const end = request + length;
    if (position == end) {
        return RequestExtent::partial;
    }

    uint8_t type = *position++;
    if (type == ThingSetBinaryRequestType::forward) {
        // node ID, then the forwarded request
        switch (skipItem(position, end)) {
            case Skip::done:
                break;
            case Skip::truncated:
                return RequestExtent::partial;
            default:
                return RequestExtent::unknown;
        }
        if (position == end) {
            // the type of the forwarded request has not arrived yet
            return RequestExtent::partial;
        }
        type = *position++;
    }

    // an endpoint, and for all but a get one more item
    int items;
    switch ((ThingSetBinaryRequestType)type) {
        case ThingSetBinaryRequestType::get:
            items = 1;
            break;
        case ThingSetBinaryRequestType::exec:
        case ThingSetBinaryRequestType::remove:
        case ThingSetBinaryRequestType::fetch:
        case ThingSetBinaryRequestType::create:
        case ThingSetBinaryRequestType::update:
            items = 2;
            break;
        default:
            return RequestExtent::unknown;
    }

    for (int i = 0; i < items; i++) {
        switch (skipItem(position, end)) {
            case Skip::done:
                break;
            case Skip::truncated:
                return RequestExtent::partial;
            default:
                return RequestExtent::unknown;
        }
    }
    return RequestExtent::complete;
}

} // namespace ThingSet
