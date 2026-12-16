/*
 * Copyright (c) 2026 Brill Power.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "thingset++/ThingSetBinaryEncoder.hpp"
#include "thingset++/ThingSetStatus.hpp"
#include "thingset++/internal/RequestFraming.hpp"
#include "gtest/gtest.h"
#include <array>
#include <map>
#include <string>
#include <vector>

using namespace ThingSet;

static void expectCompleteOnlyAtFullLength(const uint8_t *request, size_t length)
{
    for (size_t i = 0; i < length; i++) {
        ASSERT_EQ(RequestExtent::partial, getBinaryRequestExtent(request, i))
            << "with " << i << " of " << length << " bytes";
    }
    ASSERT_EQ(RequestExtent::complete, getBinaryRequestExtent(request, length));
}

static void expectCompleteOnlyAtFullLength(const std::vector<uint8_t> &request)
{
    expectCompleteOnlyAtFullLength(request.data(), request.size());
}

#define SETUP(size, verb)                                                                                              \
    uint8_t buffer[size];                                                                                              \
    buffer[0] = (uint8_t)verb;                                                                                         \
    FixedDepthThingSetBinaryEncoder encoder(buffer + 1, size - 1);

TEST(RequestFraming, GetById)
{
    SETUP(16, ThingSetBinaryRequestType::get);
    ASSERT_TRUE(encoder.encode((uint16_t)0x300));
    expectCompleteOnlyAtFullLength(buffer, 1 + encoder.getEncodedLength());
}

TEST(RequestFraming, GetByName)
{
    SETUP(64, ThingSetBinaryRequestType::get);
    ASSERT_TRUE(encoder.encode("Some/Path/To/aValue"));
    expectCompleteOnlyAtFullLength(buffer, 1 + encoder.getEncodedLength());
}

TEST(RequestFraming, FetchNull)
{
    SETUP(16, ThingSetBinaryRequestType::fetch);
    ASSERT_TRUE(encoder.encode((uint16_t)0));
    ASSERT_TRUE(encoder.encodeNull());
    expectCompleteOnlyAtFullLength(buffer, 1 + encoder.getEncodedLength());
}

TEST(RequestFraming, FetchList)
{
    SETUP(32, ThingSetBinaryRequestType::fetch);
    ASSERT_TRUE(encoder.encode((uint16_t)0x19));
    ASSERT_TRUE(encoder.encodeList((uint16_t)0x300, (uint16_t)0x1000, (uint16_t)0x601));
    expectCompleteOnlyAtFullLength(buffer, 1 + encoder.getEncodedLength());
}

TEST(RequestFraming, ExecWithoutArguments)
{
    SETUP(16, ThingSetBinaryRequestType::exec);
    ASSERT_TRUE(encoder.encode((uint16_t)0x1000));
    ASSERT_TRUE(encoder.encodeList());
    expectCompleteOnlyAtFullLength(buffer, 1 + encoder.getEncodedLength());
}

TEST(RequestFraming, ExecWithArguments)
{
    SETUP(64, ThingSetBinaryRequestType::exec);
    ASSERT_TRUE(encoder.encode("xAddNumber"));
    ASSERT_TRUE(encoder.encodeList(-70000, 3.5f, std::string("an argument")));
    expectCompleteOnlyAtFullLength(buffer, 1 + encoder.getEncodedLength());
}

TEST(RequestFraming, UpdateOfLargeArray)
{
    std::array<float, 200> values;
    for (size_t i = 0; i < values.size(); i++) {
        values[i] = 0.25f * i;
    }
    SETUP(1100, ThingSetBinaryRequestType::update);
    ASSERT_TRUE(encoder.encode(""));
    ASSERT_TRUE(encoder.encodeMapStart());
    ASSERT_TRUE(encoder.encode("largeArray"));
    ASSERT_TRUE(encoder.encode(values));
    ASSERT_TRUE(encoder.encodeMapEnd());
    ASSERT_GT(encoder.getEncodedLength(), 1000u);
    expectCompleteOnlyAtFullLength(buffer, 1 + encoder.getEncodedLength());
}

TEST(RequestFraming, UpdateOfNestedValues)
{
    std::map<std::string, std::array<uint8_t, 3>> nested = { { "first", { 1, 2, 3 } }, { "second", { 4, 5, 6 } } };
    SETUP(128, ThingSetBinaryRequestType::update);
    ASSERT_TRUE(encoder.encode((uint16_t)0));
    ASSERT_TRUE(encoder.encodeMapStart());
    ASSERT_TRUE(encoder.encode((uint16_t)0x700));
    ASSERT_TRUE(encoder.encode(nested));
    ASSERT_TRUE(encoder.encodeMapEnd());
    expectCompleteOnlyAtFullLength(buffer, 1 + encoder.getEncodedLength());
}

TEST(RequestFraming, Forward)
{
    SETUP(64, ThingSetBinaryRequestType::forward);
    ASSERT_TRUE(encoder.encode("deadbeef12345678"));
    size_t length = 1 + encoder.getEncodedLength();
    buffer[length++] = (uint8_t)ThingSetBinaryRequestType::update;
    FixedDepthThingSetBinaryEncoder forwarded(buffer + length, sizeof(buffer) - length);
    ASSERT_TRUE(forwarded.encode((uint16_t)0));
    ASSERT_TRUE(forwarded.encodeMapStart());
    ASSERT_TRUE(forwarded.encode((uint16_t)0x300));
    ASSERT_TRUE(forwarded.encode(24.0f));
    ASSERT_TRUE(forwarded.encodeMapEnd());
    expectCompleteOnlyAtFullLength(buffer, length + forwarded.getEncodedLength());
}

// an indefinite-length map holding an indefinite-length list and a text string in two pieces
TEST(RequestFraming, IndefiniteLengths)
{
    expectCompleteOnlyAtFullLength({ 0x07, 0x00, 0xbf, 0x19, 0x03, 0x00, 0x9f, 0x01, 0x82, 0x02, 0x03, 0xff,
                                  0x19, 0x03, 0x01, 0x7f, 0x62, 'a',  'b',  0x61, 'c',  0xff, 0xff });
}

// exec with a tagged argument, a 64-bit integer, a double and a byte string
TEST(RequestFraming, TagsAndWideArguments)
{
    expectCompleteOnlyAtFullLength({ 0x02, 0x19, 0x10, 0x00, 0x84, 0xc1, 0x1a, 0x65, 0x00, 0x00, 0x00,
                                  0x1b, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0xfb, 0x40,
                                  0x09, 0x21, 0xfb, 0x54, 0x44, 0x2d, 0x18, 0x43, 0x01, 0x02, 0x03 });
}

TEST(RequestFraming, NothingAtAllIsPartial)
{
    ASSERT_EQ(RequestExtent::partial, getBinaryRequestExtent(nullptr, 0));
}

// it is for the receiver to give up on it
TEST(RequestFraming, StringOfAbsurdLengthIsPartial)
{
    const uint8_t request[] = { 0x01, 0x7b, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 'a' };
    ASSERT_EQ(RequestExtent::partial, getBinaryRequestExtent(request, sizeof(request)));
}

TEST(RequestFraming, CompleteWithMoreBehindIt)
{
    const uint8_t request[] = { 0x01, 0x19, 0x03, 0x00, 0x0a, 0x0d };
    ASSERT_EQ(RequestExtent::complete, getBinaryRequestExtent(request, sizeof(request)));
}

TEST(RequestFraming, TextRequestIsUnknown)
{
    const std::string request = "?Some/Path";
    ASSERT_EQ(RequestExtent::unknown, getBinaryRequestExtent((const uint8_t *)request.data(), request.size()));
}

TEST(RequestFraming, TypesThatAreNotRequestsAreUnknown)
{
    for (uint8_t type : { 0x00, 0x03, 0x08, 0x1d, 0x1e, 0x1f, 0x85, 0xa0 }) {
        const uint8_t request[] = { type, 0x00, 0x80 };
        ASSERT_EQ(RequestExtent::unknown, getBinaryRequestExtent(request, sizeof(request))) << "type " << (int)type;
    }
}

TEST(RequestFraming, ReservedEncodingIsUnknown)
{
    const uint8_t request[] = { 0x01, 0x1c, 0x00 };
    ASSERT_EQ(RequestExtent::unknown, getBinaryRequestExtent(request, sizeof(request)));
}

TEST(RequestFraming, BreakOutsideIndefiniteLengthIsUnknown)
{
    const uint8_t endpoint[] = { 0x01, 0xff };
    ASSERT_EQ(RequestExtent::unknown, getBinaryRequestExtent(endpoint, sizeof(endpoint)));
    const uint8_t inList[] = { 0x02, 0x00, 0x82, 0x01, 0xff };
    ASSERT_EQ(RequestExtent::unknown, getBinaryRequestExtent(inList, sizeof(inList)));
}

TEST(RequestFraming, IndefiniteLengthIntegerIsUnknown)
{
    const uint8_t request[] = { 0x01, 0x1f };
    ASSERT_EQ(RequestExtent::unknown, getBinaryRequestExtent(request, sizeof(request)));
}

// for the decoder to turn down, not to be waited for
TEST(RequestFraming, NestingBeyondAnyDecoderIsUnknown)
{
    std::vector<uint8_t> request = { 0x07, 0x00 };
    request.insert(request.end(), 64, 0x81);
    ASSERT_EQ(RequestExtent::unknown, getBinaryRequestExtent(request.data(), request.size()));
}

TEST(RequestFraming, NestingWithinTheDecodersDepth)
{
    std::vector<uint8_t> request = { 0x07, 0x00 };
    request.insert(request.end(), 8, 0x81);
    request.push_back(0x00);
    expectCompleteOnlyAtFullLength(request);
}
