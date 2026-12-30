// TEST(name) { CHECK(…); CHECK_EQ(a, b); }
#pragma once

#include <cstdlib>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace check {
struct Case {
    const char *name;
    void (*run)();
};

inline std::vector<Case> &cases() {
    static std::vector<Case> all;
    return all;
}

inline int failures = 0;

struct Register {
    Register(const char *name, void (*run)()) {
        cases().push_back({name, run});
    }
};

inline void fail(int line, const std::string &what) {
    ++failures;
    std::cerr << "  FAILED line " << line << ": " << what << "\n";
}

template <typename T> std::string show(const T &value) {
    if constexpr (requires(std::ostringstream &out) { out << value; }) {
        std::ostringstream out;
        out << value;
        return out.str();
    } else {
        return "?";
    }
}

inline int run(int argc, char **argv) {
    int ran = 0;
    int bad = 0;
    for (const auto &test : cases()) {
        if (argc > 1 && std::string(argv[1]) != test.name) {
            continue;
        }
        const int before = failures;
        test.run();
        ++ran;
        bad += failures != before;
        std::cout << (failures == before ? "ok    " : "FAIL  ") << test.name << "\n";
    }
    std::cout << ran - bad << "/" << ran << " passed\n";
    return bad || !ran;
}
} // namespace check

#define TEST(id)                                                                                             \
    static void test_##id();                                                                                 \
    static const check::Register register_##id(#id, test_##id);                                              \
    static void test_##id()
#define CHECK(condition)                                                                                     \
    do {                                                                                                     \
        if (!(condition)) check::fail(__LINE__, #condition);                                                 \
    } while (0)
#define CHECK_EQ(actual, expected)                                                                           \
    do {                                                                                                     \
        const auto actual_ = (actual);                                                                       \
        const auto expected_ = (expected);                                                                   \
        if (!(actual_ == expected_))                                                                         \
            check::fail(                                                                                     \
                __LINE__, #actual " is [" + check::show(actual_) + "], not [" + check::show(expected_) + "]" \
            );                                                                                               \
    } while (0)
