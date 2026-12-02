/*
 * Copyright (c) 2026 Brill Power.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#pragma once

#include <cstddef>
#include <cstdint>

namespace ThingSet {

/// @brief How much of a request there is in what a stream has delivered so far.
enum struct RequestExtent
{
    /// @brief All of the request is there.
    whole,
    /// @brief The request breaks off: the rest of it is still to come.
    partial,
    /// @brief It cannot be told. What there is does not start as a binary request does,
    /// or is not well-formed, and nothing says how much more of it there would be.
    unknown,
};

/// @brief Tells whether a binary request is all there.
///
/// A stream such as TCP delivers bytes, not messages: a request may arrive in several
/// pieces, and a binary request does not begin with its length. Where it ends follows
/// from what it is made of, which is its type and then one or two CBOR data items.
/// @param request What has been received.
/// @param length The number of bytes received.
/// @return What there is of the request.
RequestExtent binaryRequestExtent(const uint8_t *request, size_t length);

} // namespace ThingSet
