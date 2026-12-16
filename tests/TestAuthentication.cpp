/*
 * Copyright (c) 2026 Brill Power.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "ServerTestUtilities.hpp"
#include "gtest/gtest.h"
#include <thingset++/ThingSet.hpp>
#include <thingset++/ThingSetAuthFunction.hpp>
#include <thingset++/ThingSetServer.hpp>
#include <optional>
#include <string>

using namespace ThingSet;

class Authentication : public ::testing::Test
{
protected:
    TestableServer server;
    TestableServer otherServer;

    bool userCalled = false;
    bool expertCalled = false;
    bool manufacturerCalled = false;

    ThingSetAuthFunction<0xC000, 0, "xAuth"> xAuth { [](const std::string &password) -> std::optional<ThingSetAccess> {
        if (password.empty()) {
            return ThingSetAccess::userReadWrite;
        }
        if (password == "expert") {
            return ThingSetAccess::userReadWrite | ThingSetAccess::expertReadWrite;
        }
        if (password == "maker") {
            return ThingSetAccess::anyReadWrite;
        }
        return std::nullopt;
    } };

    ThingSetGroup<0xC100, 0, "Auth"> group;
    ThingSetUserFunction<0xC101, 0xC100, "xUser", void> xUser { [this]() { userCalled = true; } };
    ThingSetAdvancedFunction<0xC102, 0xC100, "xExpert", void> xExpert { [this]() { expertCalled = true; } };
    ThingSetManufacturerFunction<0xC103, 0xC100, "xMfr", void> xMfr { [this]() { manufacturerCalled = true; } };
    ThingSetReadManufacturerWriteProperty<uint32_t> sMfr { 0xC104, 0xC100, "sMfr", 1 };

    void SetUp() override
    {
        server.setAccess(ThingSetAccess::userReadWrite);
        otherServer.setAccess(ThingSetAccess::userReadWrite);
    }

    std::string text(TestableServer &target, const std::string &request)
    {
        std::string req = request;
        uint8_t response[256];
        int len = target.handleTextRequest((uint8_t *)req.data(), req.size(), response, sizeof(response));
        if (len <= 0) {
            return "<" + std::to_string(len) + ">";
        }
        std::string out((char *)response, len);
        while (!out.empty() && out.back() == ' ') {
            out.pop_back();
        }
        return out;
    }

    std::string text(const std::string &request)
    {
        return text(server, request);
    }

    std::string binary(const std::string &requestHex)
    {
        std::vector<uint8_t> req = fromHex(requestHex);
        uint8_t response[256];
        int len = server.handleBinaryRequest(req.data(), req.size(), response, sizeof(response));
        char hex[4];
        std::string out;
        for (int i = 0; i < len; i++) {
            snprintf(hex, sizeof(hex), i == 0 ? "%02X" : " %02X", response[i]);
            out += hex;
        }
        return out;
    }
};

TEST_F(Authentication, LockedServerRunsUserFunctionsOnly)
{
    EXPECT_EQ(":84 null", text("!Auth/xUser []"));
    EXPECT_EQ(":A3", text("!Auth/xExpert []"));
    EXPECT_EQ(":A3", text("!Auth/xMfr []"));
    EXPECT_TRUE(userCalled);
    EXPECT_FALSE(expertCalled);
    EXPECT_FALSE(manufacturerCalled);
}

TEST_F(Authentication, LockedServerRejectsManufacturerWrite)
{
    EXPECT_EQ(":A3", text("=Auth {\"sMfr\":5}"));
    EXPECT_EQ(1u, sMfr.getValue());
    EXPECT_EQ(":85 1", text("?Auth/sMfr"));
}

TEST_F(Authentication, ExpertPasswordUnlocksExpertOnly)
{
    EXPECT_EQ(":84 0", text("!xAuth [\"expert\"]"));
    EXPECT_EQ(":84 null", text("!Auth/xExpert []"));
    EXPECT_EQ(":A3", text("!Auth/xMfr []"));
    EXPECT_TRUE(expertCalled);
    EXPECT_FALSE(manufacturerCalled);
}

TEST_F(Authentication, ManufacturerPasswordUnlocksEverything)
{
    EXPECT_EQ(":84 0", text("!xAuth [\"maker\"]"));
    EXPECT_EQ(":84 null", text("!Auth/xUser []"));
    EXPECT_EQ(":84 null", text("!Auth/xExpert []"));
    EXPECT_EQ(":84 null", text("!Auth/xMfr []"));
    EXPECT_EQ(":84", text("=Auth {\"sMfr\":5}"));
    EXPECT_EQ(5u, sMfr.getValue());
}

TEST_F(Authentication, WrongPasswordIsUnauthorisedAndKeepsAccess)
{
    EXPECT_EQ(":A1", text("!xAuth [\"guess\"]"));
    EXPECT_EQ(ThingSetAccess::userReadWrite, server.getAccess());
    EXPECT_EQ(":84 0", text("!xAuth [\"maker\"]"));
    EXPECT_EQ(":A1", text("!xAuth [\"guess\"]"));
    EXPECT_EQ(ThingSetAccess::anyReadWrite, server.getAccess());
}

TEST_F(Authentication, EmptyPasswordLocksAgain)
{
    EXPECT_EQ(":84 0", text("!xAuth [\"maker\"]"));
    EXPECT_EQ(":84 0", text("!xAuth [\"\"]"));
    EXPECT_EQ(":A3", text("!Auth/xMfr []"));
    EXPECT_FALSE(manufacturerCalled);
}

TEST_F(Authentication, UnlockAppliesToCallingServerOnly)
{
    EXPECT_EQ(":84 0", text(server, "!xAuth [\"maker\"]"));
    EXPECT_EQ(":A3", text(otherServer, "!Auth/xMfr []"));
    EXPECT_FALSE(manufacturerCalled);
    EXPECT_EQ(":84 null", text(server, "!Auth/xMfr []"));
    EXPECT_TRUE(manufacturerCalled);
}

TEST_F(Authentication, BinaryUnlockById)
{
    EXPECT_EQ("A3", binary("02 19 C103 80"));
    EXPECT_EQ("84 F6 00", binary("02 19 C000 81 65 6D616B6572")); /* !0xC000 ["maker"] */
    EXPECT_EQ("84 F6 F6", binary("02 19 C103 80"));
    EXPECT_TRUE(manufacturerCalled);
}

TEST_F(Authentication, BinaryWrongPasswordIsUnauthorised)
{
    EXPECT_EQ("A1", binary("02 19 C000 81 65 6775657373")); /* !0xC000 ["guess"] */
}

TEST_F(Authentication, MalformedArgumentsAreBadRequest)
{
    EXPECT_EQ(":A0", text("!xAuth [1]"));
    EXPECT_EQ(ThingSetAccess::userReadWrite, server.getAccess());
}

TEST_F(Authentication, GetStillDescribesTheFunction)
{
    EXPECT_EQ(':', text("?xAuth")[0]);
    EXPECT_NE(":A3", text("?xAuth").substr(0, 3));
}

TEST(AuthenticationDefault, ServerWithoutKconfigGrantsEveryRole)
{
    TestableServer fresh;
    EXPECT_EQ(ThingSetAccess::anyReadWrite, fresh.getAccess());
}
