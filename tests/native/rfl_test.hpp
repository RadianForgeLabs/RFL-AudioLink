#pragma once

#include <cmath>
#include <functional>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace rfl::test {

struct TestCase {
    std::string name;
    std::function<void()> fn;
};

inline std::vector<TestCase>& registry() {
    static std::vector<TestCase> cases;
    return cases;
}

inline int& failure_count() {
    static int count = 0;
    return count;
}

struct Registrar {
    Registrar(const char* name, std::function<void()> fn) {
        registry().push_back({name, std::move(fn)});
    }
};

inline void fail(const char* file, int line, const std::string& msg) {
    ++failure_count();
    std::cerr << "  [FAIL] " << file << ":" << line << " — " << msg << "\n";
}

inline int run_all() {
    int passed = 0;
    int failed = 0;
    for (const auto& tc : registry()) {
        const int before = failure_count();
        try {
            tc.fn();
        } catch (const std::exception& ex) {
            fail(__FILE__, __LINE__, std::string("Uncaught exception: ") + ex.what());
        }
        if (failure_count() == before) {
            std::cout << "[PASS] " << tc.name << "\n";
            ++passed;
        } else {
            std::cout << "[FAIL] " << tc.name << "\n";
            ++failed;
        }
    }
    std::cout << "\nSummary: " << passed << " passed, " << failed << " failed.\n";
    return failed == 0 ? 0 : 1;
}

} // namespace rfl::test

#define RFL_TEST(name) \
    static void rfl_test_fn_##name(); \
    static ::rfl::test::Registrar rfl_test_reg_##name(#name, rfl_test_fn_##name); \
    static void rfl_test_fn_##name()

#define RFL_EXPECT_TRUE(cond) \
    do { if (!(cond)) { ::rfl::test::fail(__FILE__, __LINE__, "Expected true: " #cond); } } while (0)

#define RFL_EXPECT_EQ(a, b) \
    do { \
        const auto _va = (a); \
        const auto _vb = (b); \
        if (!(_va == _vb)) { \
            std::ostringstream _oss; \
            _oss << "Expected " << #a << " == " << #b << " (got " << _va << " vs " << _vb << ")"; \
            ::rfl::test::fail(__FILE__, __LINE__, _oss.str()); \
        } \
    } while (0)

#define RFL_EXPECT_NEAR(a, b, tol) \
    do { \
        const double _va = static_cast<double>(a); \
        const double _vb = static_cast<double>(b); \
        if (std::fabs(_va - _vb) > static_cast<double>(tol)) { \
            std::ostringstream _oss; \
            _oss << "Expected " << #a << " ~= " << #b << " (got " << _va << " vs " << _vb << ", tol " << (tol) << ")"; \
            ::rfl::test::fail(__FILE__, __LINE__, _oss.str()); \
        } \
    } while (0)
