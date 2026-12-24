#pragma once

#include <cstdio>
#include <functional>
#include <iostream>
#include <string>
#include <vector>

// A minimal test framework: TEST(name) { CHECK(condition); CHECK_EQUAL(actual, expected); }
namespace nukleus::test
{
struct UnitTest
{
    const char *name;
    void (*run)();
};

inline std::vector<UnitTest> &unitTests()
{
    static std::vector<UnitTest> tests;
    return tests;
}

inline int &failedChecks()
{
    static int count = 0;
    return count;
}

struct AddUnitTest
{
    AddUnitTest(const char *name, void (*run)()) { unitTests().push_back({name, run}); }
};

inline void check(bool holds, const char *text, const char *file, int line)
{
    if (holds) return;
    ++failedChecks();
    std::cerr << file << ':' << line << ": not so: " << text << '\n';
}

template<typename Actual, typename Expected>
void checkEqual(const Actual &actual, const Expected &expected, const char *text, const char *file, int line)
{
    if (actual == expected) return;
    ++failedChecks();
    std::cerr << file << ':' << line << ": " << text << "\n  actual:   " << actual << "\n  expected: " << expected << '\n';
}

// Runs every test, or those of one part when the tests are split to run side by side.
inline int runUnitTests(std::size_t part = 0, std::size_t parts = 1)
{
    for (std::size_t index = part; index < unitTests().size(); index += parts) {
        const auto &test = unitTests()[index];
        const int before = failedChecks();
        test.run();
        std::cout << (failedChecks() == before ? "PASS " : "FAIL ") << test.name << '\n';
    }
    return failedChecks() ? 1 : 0;
}
} // namespace nukleus::test

#define TEST(name)                                                                                                                \
    static void test_##name();                                                                                                    \
    static const nukleus::test::AddUnitTest add_##name(#name, test_##name);                                                       \
    static void test_##name()
#define CHECK(condition) nukleus::test::check((condition), #condition, __FILE__, __LINE__)
#define CHECK_EQUAL(actual, expected) nukleus::test::checkEqual((actual), (expected), #actual, __FILE__, __LINE__)
