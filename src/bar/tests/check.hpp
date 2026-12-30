// Minimal test harness: TEST(name) { CHECK(…); CHECK_EQ(a, b); }
#pragma once

#include <cstdio>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include <filesystem>
#include <fstream>
#include <unistd.h>

namespace check {

struct Case {
    const char* name;
    void (*run)();
};
inline std::vector<Case>& cases() {
    static std::vector<Case> all;
    return all;
}
inline int passed = 0, failed = 0;
struct Register {
    Register(const char* name, void (*run)()) { cases().push_back({name, run}); }
};

inline void report(bool ok, const char* file, int line, const std::string& text) {
    ok ? passed++ : failed++;
    if (!ok) std::cerr << "    FAILED " << file << ":" << line << ": " << text << "\n";
}

template <typename T>
std::string show(const T& value) {
    if constexpr (requires(std::ostringstream& s) { s << value; }) {
        std::ostringstream s;
        s << value;
        return s.str();
    } else {
        return "?";
    }
}

inline int runAll(int argc, char** argv) {
    int bad = 0, ran = 0;
    for (const Case& c : cases()) {
        if (argc > 1 && std::string(argv[1]) != c.name) continue;
        const int before = failed;
        std::cout << "[ RUN  ] " << c.name << std::endl;
        c.run();
        ran++;
        const bool ok = failed == before;
        bad += !ok;
        std::cout << (ok ? "[  OK  ] " : "[ FAIL ] ") << c.name << std::endl;
    }
    std::cout << ran - bad << "/" << ran << " tests passed, " << passed << "/" << passed + failed << " checks passed"
              << std::endl;
    return bad || !ran ? 1 : 0;
}

// A scratch directory that goes away with the object
struct TempDir {
    std::string path;
    TempDir() {
        std::string name = std::filesystem::temp_directory_path().string() + "/os-shell-bar-XXXXXX";
        path = mkdtemp(name.data());
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
    TempDir(const TempDir&) = delete;
    std::string write(const std::string& relative, const std::string& content, bool executable = false) const {
        const std::filesystem::path file = path + "/" + relative;
        std::filesystem::create_directories(file.parent_path());
        std::ofstream(file, std::ios::binary) << content;
        if (executable) std::filesystem::permissions(file, std::filesystem::perms::owner_all);
        return file;
    }
    std::string read(const std::string& relative) const {
        std::ifstream in(path + "/" + relative, std::ios::binary);
        std::ostringstream s;
        s << in.rdbuf();
        return s.str();
    }
};

} // namespace check

#define TEST(id)                                                   \
    static void test_##id();                                       \
    static const check::Register register_##id(#id, test_##id);    \
    static void test_##id()
#define CHECK(condition) check::report(bool(condition), __FILE__, __LINE__, #condition)
#define CHECK_EQ(actual, expected)                                                                               \
    do {                                                                                                         \
        const auto a_ = (actual);                                                                               \
        const auto e_ = (expected);                                                                             \
        check::report(a_ == e_, __FILE__, __LINE__,                                                              \
                      std::string(#actual " == " #expected ", got ") + check::show(a_) + ", expected " + check::show(e_)); \
    } while (0)
// Ends the test: what follows would crash without it
#define REQUIRE(condition)                                                       \
    do {                                                                         \
        const bool ok_ = bool(condition);                                        \
        check::report(ok_, __FILE__, __LINE__, #condition);                      \
        if (!ok_) return;                                                        \
    } while (0)
