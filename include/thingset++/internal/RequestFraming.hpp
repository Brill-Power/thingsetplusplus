/*
 * Copyright (c) 2026 Brill Power.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#pragma once

#include <cstddef>
#include <cstdint>

namespace ThingSet {

enum struct RequestExtent
{
    complete,
    partial,
    /// @brief Not a well-formed binary request, so its length cannot be told.
    unknown,
};

/// @brief Tells whether a binary request has arrived in full. A stream such as TCP may
/// deliver it in pieces, and a request does not begin with its length.
RequestExtent getBinaryRequestExtent(const uint8_t *request, size_t length);

} // namespace ThingSet
