/*
 * Copyright (c) 2025 Brill Power.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "thingset++/ThingSetTextEncoder.hpp"
#include <cstdarg>
#include <cstdio>
#include <inttypes.h>

#ifndef CONFIG_THINGSET_PLUS_PLUS_TEXT_FLOAT_PRECISION
#define CONFIG_THINGSET_PLUS_PLUS_TEXT_FLOAT_PRECISION 6
#endif

#define TS_PP_STR_(x)    #x
#define TS_PP_STR(x)     TS_PP_STR_(x)
#define TS_FLOAT_FORMAT  "%." TS_PP_STR(CONFIG_THINGSET_PLUS_PLUS_TEXT_FLOAT_PRECISION) "f"

namespace ThingSet {

bool ThingSetTextEncoder::append(const std::string_view &text)
{
    if (text.size() > _responseSize - _responsePosition) {
        return false;
    }
    memcpy(_responseBuffer + _responsePosition, text.data(), text.size());
    _responsePosition += text.size();
    return true;
}

bool ThingSetTextEncoder::appendFormat(const char *format, ...)
{
    /* vsnprintf always terminates what it writes. Formatting straight into the response
     * buffer would therefore cost a value that needs exactly what is left of the buffer
     * its last character, so the text is formatted here first. This is long enough for
     * any integer and for any float (39 digits, the point, the fraction and a sign). */
    char text[48];
    va_list arguments;

    va_start(arguments, format);
    int length = vsnprintf(text, sizeof(text), format, arguments);
    va_end(arguments);
    if (length < 0) {
        return false;
    }
    if ((size_t)length < sizeof(text)) {
        return append(std::string_view(text, length));
    }

    /* Longer than that, which only a very large double is (up to some 320 characters):
     * format it in place after all, with room for the terminator. */
    size_t available = _responseSize - _responsePosition;
    va_start(arguments, format);
    length = vsnprintf(_responseBuffer + _responsePosition, available, format, arguments);
    va_end(arguments);
    if (length < 0 || (size_t)length >= available) {
        return false;
    }
    _responsePosition += length;
    return true;
}

bool ThingSetTextEncoder::encode(const std::string_view &value)
{
    return encode(value.data());
}

bool ThingSetTextEncoder::encode(std::string_view &value)
{
    return encode(value.data());
}

bool ThingSetTextEncoder::encode(const std::string &value)
{
    return encode(value.c_str());
}

bool ThingSetTextEncoder::encode(std::string &value)
{
    return encode(value.c_str());
}

bool ThingSetTextEncoder::encode(const char *value)
{
    return append('"') && append(std::string_view(value)) && append('"');
}

bool ThingSetTextEncoder::encode(char *value)
{
    return encode(static_cast<const char *>(value));
}

bool ThingSetTextEncoder::encode(const float &value)
{
    return appendFormat(TS_FLOAT_FORMAT, (double)value);
}

bool ThingSetTextEncoder::encode(const float *value)
{
    return appendFormat(TS_FLOAT_FORMAT, (double)*value);
}

bool ThingSetTextEncoder::encode(const double &value)
{
    return appendFormat(TS_FLOAT_FORMAT, value);
}

bool ThingSetTextEncoder::encode(const double *value)
{
    return appendFormat(TS_FLOAT_FORMAT, *value);
}

bool ThingSetTextEncoder::encode(const bool &value)
{
    return append(std::string_view(value ? "true" : "false"));
}

bool ThingSetTextEncoder::encode(const bool *value)
{
    return encode(*value);
}

bool ThingSetTextEncoder::encode(const uint8_t &value)
{
    return appendFormat("%" PRIu8, value);
}

bool ThingSetTextEncoder::encode(const uint8_t *value)
{
    return appendFormat("%" PRIu8, *value);
}

bool ThingSetTextEncoder::encode(const uint16_t &value)
{
    return appendFormat("%" PRIu16, value);
}

bool ThingSetTextEncoder::encode(const uint16_t *value)
{
    return appendFormat("%" PRIu16, *value);
}

bool ThingSetTextEncoder::encode(const uint32_t &value)
{
    return appendFormat("%" PRIu32, value);
}

bool ThingSetTextEncoder::encode(const uint32_t *value)
{
    return appendFormat("%" PRIu32, *value);
}

bool ThingSetTextEncoder::encode(const uint64_t &value)
{
    return appendFormat("%" PRIu64, value);
}

bool ThingSetTextEncoder::encode(const uint64_t *value)
{
    return appendFormat("%" PRIu64, *value);
}

bool ThingSetTextEncoder::encode(const int8_t &value)
{
    return appendFormat("%" PRIi8, value);
}

bool ThingSetTextEncoder::encode(const int8_t *value)
{
    return appendFormat("%" PRIi8, *value);
}

bool ThingSetTextEncoder::encode(const int16_t &value)
{
    return appendFormat("%" PRIi16, value);
}

bool ThingSetTextEncoder::encode(const int16_t *value)
{
    return appendFormat("%" PRIi16, *value);
}

bool ThingSetTextEncoder::encode(const int32_t &value)
{
    return appendFormat("%" PRIi32, value);
}

bool ThingSetTextEncoder::encode(const int32_t *value)
{
    return appendFormat("%" PRIi32, *value);
}

bool ThingSetTextEncoder::encode(const int64_t &value)
{
    return appendFormat("%" PRIi64, value);
}

bool ThingSetTextEncoder::encode(const int64_t *value)
{
    return appendFormat("%" PRIi64, *value);
}

bool ThingSetTextEncoder::encodeNull()
{
    return append(std::string_view("null"));
}

bool ThingSetTextEncoder::encodePreamble()
{
    return true;
}

bool ThingSetTextEncoder::encodeMapStart()
{
    _depth++;
    return append('{');
}

bool ThingSetTextEncoder::encodeMapStart(const uint32_t &)
{
    return encodeMapStart();
}

bool ThingSetTextEncoder::encodeMapEnd()
{
    _depth--;
    // Every key-value pair is emitted with a trailing separator, so strip it
    // here, but only if the last character actually is one. An empty map has
    // no separator and we'd otherwise eat the opening '{'
    if (_responsePosition > 0 && _responseBuffer[_responsePosition - 1] == ',') {
        _responsePosition--;
    }
    return append('}');
}

bool ThingSetTextEncoder::encodeMapEnd(const uint32_t &)
{
    return encodeMapEnd();
}

bool ThingSetTextEncoder::encodeListStart()
{
    _depth++;
    return append('[');
}

bool ThingSetTextEncoder::encodeListStart(const uint32_t &)
{
    return encodeListStart();
}

bool ThingSetTextEncoder::encodeListEnd()
{
    _depth--;
    // As with encodeMapEnd: only strip the trailing separator if one exists
    if (_responsePosition > 0 && _responseBuffer[_responsePosition - 1] == ',') {
        _responsePosition--;
    }
    return append(']');
}

bool ThingSetTextEncoder::encodeListEnd(const uint32_t &)
{
    return encodeListEnd();
}

bool ThingSetTextEncoder::encodeBytes(const uint8_t *, const size_t &)
{
    return false;
}

bool ThingSetTextEncoder::encodeListSeparator()
{
    return append(',');
}

bool ThingSetTextEncoder::encodeKeyValuePairSeparator()
{
    return append(':');
}

bool ThingSetTextEncoder::encodeKeysAsIds() const
{
    return false;
}

bool ThingSetTextEncoder::renderGroupAsOutline() const
{
    return any(_opts, TextEncoderOptions::outlineGroups) && _depth > 0;
}

size_t ThingSetTextEncoder::renderedListLength(const size_t &size)
{
#if defined(CONFIG_THINGSET_PLUS_PLUS_TEXT_ARRAY_MAX) && CONFIG_THINGSET_PLUS_PLUS_TEXT_ARRAY_MAX > 0
    if (any(_opts, TextEncoderOptions::abbreviateArrays)
        && _depth > 0
        && size > (size_t)CONFIG_THINGSET_PLUS_PLUS_TEXT_ARRAY_MAX) {
        return CONFIG_THINGSET_PLUS_PLUS_TEXT_ARRAY_MAX;
    }
#endif
    return size;
}

bool ThingSetTextEncoder::encodeTruncationMarker()
{
    return append('.') && append('.') && append('.');
}

} // namespace ThingSet