/*
 * Copyright (c) 2026 Brill Power.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#pragma once

#include "thingset++/ThingSetCustomRequestHandler.hpp"
#include "thingset++/ThingSetFunction.hpp"
#include "thingset++/ThingSetStatus.hpp"
#include <functional>
#include <optional>
#include <string>
#include <tuple>

namespace ThingSet {

/// @brief A function taking one string, a password, that sets the access level
/// of the server through which it is called. Any role may call it.
/// @tparam Id The unique integer ID of the ThingSet node. Id + 1 is used by its
/// argument.
/// @tparam ParentId The integer ID of the parent node.
/// @tparam Name The name of the node.
template <uint16_t Id, uint16_t ParentId, StringLiteral Name>
class ThingSetAuthFunction
    : public ThingSetFunction<Id, ParentId, Name, ThingSetAccess::anyWrite, Id + 1, ThingSetParameterNames<>, int,
                              std::string>,
      public ThingSetCustomRequestHandler
{
public:
    /// @brief Maps a password to the access level it grants, or to nothing if it
    /// is not accepted. A rejected password leaves the access level unchanged
    /// and the request fails with ThingSetStatusCode::unauthorised.
    using Validator = std::function<std::optional<ThingSetAccess>(const std::string &)>;

private:
    using Base = ThingSetFunction<Id, ParentId, Name, ThingSetAccess::anyWrite, Id + 1, ThingSetParameterNames<>, int,
                                  std::string>;

    Validator _validator;

public:
    ThingSetAuthFunction(Validator validator) : Base([](std::string) { return 0; }), _validator(validator)
    {}

    bool tryCastTo(ThingSetNodeType type, void **target) override
    {
        if (type == ThingSetNodeType::requestHandler) {
            *target = static_cast<ThingSetCustomRequestHandler *>(this);
            return true;
        }
        return Base::tryCastTo(type, target);
    }

    int handleRequest(ThingSetRequestContext &context) override
    {
        if (!context.isExec()) {
            return 0;
        }
        std::tuple<std::string> arguments;
        context.encoder().encodePreamble();
        if (!context.decoder().decodeList(arguments)) {
            context.setStatus(ThingSetStatusCode::badRequest);
            return context.getHeaderLength();
        }
        std::optional<ThingSetAccess> granted = _validator(std::get<0>(arguments));
        if (!granted.has_value()) {
            context.setStatus(ThingSetStatusCode::unauthorised);
            return context.getHeaderLength();
        }
        context.serverAccess() = granted.value();
        if (!context.encoder().encode(0)) {
            context.setStatus(ThingSetStatusCode::internalServerError);
            return context.getHeaderLength();
        }
        context.setStatus(ThingSetStatusCode::changed);
        return context.encoder().getEncodedLength() + context.getHeaderLength();
    }
};

} // namespace ThingSet
