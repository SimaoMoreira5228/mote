#pragma once

#include <cstdio>
#include <functional>
#include <string>
#include <vector>

namespace mote::test {

struct TestCase {
    std::string name;
    std::function<void()> run;
};

struct Failure {
    std::string file;
    int line = 0;
    std::string message;
};

__unsafe bool registerTest(const char* name, std::function<void()> run);
__unsafe size_t testCount();
__unsafe std::string testName(size_t index);
__unsafe void runTest(size_t index);
__unsafe void addFailure(const Failure& failure);
__unsafe void clearFailures();
__unsafe int failureCount();
__unsafe std::vector<Failure> failureSnapshot();
__unsafe void reportFailure(const char* file, int line, const std::string& message);

}

#define MOTE_TEST_CASE_IMPL(name)                                                                  \
    __unsafe static void test_##name();                                                            \
    namespace {                                                                                    \
    __unsafe const bool registered_##name = mote::test::registerTest(#name, test_##name);          \
    }                                                                                              \
    __unsafe static void test_##name()

#define MOTE_TEST(name) MOTE_TEST_CASE_IMPL(name)

#define MOTE_CHECK(condition)                                                                      \
    do {                                                                                           \
        if (!(condition)) {                                                                        \
            mote::test::reportFailure(__FILE__, __LINE__, #condition);                             \
        }                                                                                          \
    } while (false)

#define MOTE_REQUIRE(condition)                                                                    \
    do {                                                                                           \
        if (!(condition)) {                                                                        \
            mote::test::reportFailure(__FILE__, __LINE__, #condition);                             \
            return;                                                                                \
        }                                                                                          \
    } while (false)

#define MOTE_CHECK_EQ(actual, expected)                                                            \
    do {                                                                                           \
        const auto actualValue = (actual);                                                         \
        const auto expectedValue = (expected);                                                     \
        if (!(actualValue == expectedValue)) {                                                     \
            mote::test::reportFailure(                                                             \
                __FILE__,                                                                          \
                __LINE__,                                                                          \
                std::string(#actual) + " == " + #expected                                          \
            );                                                                                     \
        }                                                                                          \
    } while (false)
