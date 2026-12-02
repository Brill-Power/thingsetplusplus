cmake_minimum_required(VERSION 3.13.1)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# set(CMAKE_CXX_FLAGS -O3)
set(ENABLE_ASIO ON)
set(ENABLE_SOCKETS ON)
set(ENABLE_SERVER ON)
set(ENABLE_CLIENT ON)
set(ENABLE_TEXT_MODE ON)
set(DEBUG_LOGGING ON)

project(thingset_test LANGUAGES C CXX VERSION 1.0.0)

add_subdirectory(../googletest googletest)
add_subdirectory(../ thingset++)

add_executable(testapp)
include_directories(include ../include ../zcbor/include ../asio/asio/include)

target_sources(testapp PRIVATE TestBinaryEncoder.cpp
    TestStreamingBinaryEncoder.cpp
    TestBinaryDecoder.cpp
    TestTextEncoder.cpp
    TestTextDecoder.cpp
    TestCompatibility.cpp
    TestIntrusiveLinkedList.cpp
    TestProperties.cpp
    TestRecordMembers.cpp
    TestRecordMemberNamespaces.cpp
    TestFunctions.cpp
    TestSubsets.cpp
    TestAsioIpClientServer.cpp
    TestAsioIpPublishSubscribe.cpp
    TestBinaryEncodingRecords.cpp
    TestBinaryDecodingRecords.cpp
    TestTextEncodingRecords.cpp
    TestRequestFraming.cpp
    TestRequestRewriter.cpp
    TestEui.cpp
    TestClient.cpp
    TestServer.cpp
    TestServerProtocol.cpp)

# regrettably exlcude this test until we figure out why Socket server is broken on macOS
if(NOT APPLE)
    target_sources(testapp PRIVATE TestSocketIpClientServer.cpp TestSocketIpPublishSubscribe.cpp)
endif()

target_link_libraries(testapp PRIVATE thingset++)
target_link_libraries(testapp PRIVATE gtest_main)

target_compile_definitions(testapp PRIVATE CONFIG_THINGSET_PLUS_PLUS_TEXT_ARRAY_MAX=3)
target_compile_definitions(thingset++ PRIVATE CONFIG_THINGSET_PLUS_PLUS_TEXT_ARRAY_MAX=3)

enable_testing()