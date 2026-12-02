/*
 * Copyright (c) 2025 Brill Power.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#pragma once

#include "thingset++/ThingSetEncoder.hpp"
#include <cstring>
#include <string_view>

#define TEXT_ENCODER_BUFFER_SIZE 1024

namespace ThingSet {

/// @brief Text protocol encoder for ThingSet.
class ThingSetTextEncoder : public ThingSetEncoder
{
private: // todo repeated label?
    char *_responseBuffer;
    size_t _responseSize;
    size_t _responsePosition;
    uint8_t _depth;
    TextEncoderOptions _opts;

public:
    template <size_t Size>
    ThingSetTextEncoder(std::array<char, Size> buffer,
                        TextEncoderOptions opts = TextEncoderOptions::none)
        : ThingSetTextEncoder(buffer.data(), buffer.size(), opts)
    {}
    ThingSetTextEncoder(char *buffer, size_t size,
                        TextEncoderOptions opts = TextEncoderOptions::none)
        : _responseBuffer(buffer), _responseSize(size), _responsePosition(0),
          _depth(0), _opts(opts)
    {}

    void setOptions(TextEncoderOptions opts) { _opts = opts; }
    TextEncoderOptions getOptions() const { return _opts; }

    size_t getEncodedLength() const override
    {
        return _responsePosition;
    }

    using ThingSetEncoder::encode;
    bool encode(const std::string_view &value) override;
    bool encode(std::string_view &value) override;
    bool encode(const std::string &value) override;
    bool encode(std::string &value) override;
    bool encode(const char *value) override;
    bool encode(char *value) override;
    bool encode(const float &value) override;
    bool encode(const float *value) override;
    bool encode(const double &value) override;
    bool encode(const double *value) override;
    bool encode(const bool &value) override;
    bool encode(const bool *value) override;
    bool encode(const uint8_t &value) override;
    bool encode(const uint8_t *value) override;
    bool encode(const uint16_t &value) override;
    bool encode(const uint16_t *value) override;
    bool encode(const uint32_t &value) override;
    bool encode(const uint32_t *value) override;
    bool encode(const uint64_t &value) override;
    bool encode(const uint64_t *value) override;
    bool encode(const int8_t &value) override;
    bool encode(const int8_t *value) override;
    bool encode(const int16_t &value) override;
    bool encode(const int16_t *value) override;
    bool encode(const int32_t &value) override;
    bool encode(const int32_t *value) override;
    bool encode(const int64_t &value) override;
    bool encode(const int64_t *value) override;
    bool encodeNull() override;
    bool encodePreamble() override;
    /// @brief Encode the start of a list. In forward-only encoding scenarios, you should
    /// use the overload which allows the number of elements in the list to be specified in
    /// advance.
    /// @return True if encoding succeeded, otherwise false.
    bool encodeListStart() override;
    /// @brief Encode the start of a list, specifying the number of elements the list
    /// will contain.
    /// @param count The number of elements in the list.
    /// @return True if encoding succeeded, otherwise false.
    bool encodeListStart(const uint32_t &count) override;
    bool encodeListEnd() override;
    /// @brief Encode the end of a list, specifying the number of elements the list
    /// contained. It should match the number passed to @ref encodeListStart.
    /// @param count The number of elements in the list.
    /// @return True if encoding succeeded, otherwise false.
    bool encodeListEnd(const uint32_t &count) override;
    bool encodeMapStart() override;
    /// @brief Encode the start of a map, specifying the number of key-value pairs the map
    /// will contain.
    /// @param count The number of pairs in the map.
    /// @return True if encoding succeeded, otherwise false.
    bool encodeMapStart(const uint32_t &count) override;
    bool encodeMapEnd() override;
    /// @brief Encode the end of a map, specifying the number of key-value pairs the map
    /// contained. It should match the number passed to @ref encodeMapStart.
    /// @param count The number of pairs in the map.
    /// @return True if encoding succeeded, otherwise false.
    bool encodeMapEnd(const uint32_t &count) override;
    /// @brief Encode an array of bytes of length @see size.
    /// @param buffer The array to encode.
    /// @param size The number of bytes in the array.
    /// @return True if encoding succeeded, otherwise false.
    bool encodeBytes(const uint8_t *buffer, const size_t &size) override;

    bool encodeKeysAsIds() const override;
    bool renderGroupAsOutline() const override;
    size_t renderedListLength(const size_t &size) override;
    bool encodeTruncationMarker() override;

protected:
    bool encodeListSeparator() override;
    bool encodeKeyValuePairSeparator() override;

private:
    inline bool append(const char value)
    {
        if (_responsePosition >= _responseSize) {
            return false;
        }
        _responseBuffer[_responsePosition++] = value;
        return true;
    }

    /// @brief Adds text to the response buffer.
    /// @return True if it fitted. If not, nothing is added.
    bool append(const std::string_view &text);

    /// @brief Adds text to the response buffer, formatted as by printf. The compiler
    /// checks the arguments against the format.
    /// @return True if it fitted. If not, nothing is added.
    [[gnu::format(printf, 2, 3)]] bool appendFormat(const char *format, ...);
};

}; // namespace ThingSet
