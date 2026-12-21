#pragma once

#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace daw::test {

struct Failure : std::runtime_error {
    using std::runtime_error::runtime_error;
};

using TestFn = void (*)();

struct TestCase {
    std::string name;
    TestFn fn = nullptr;
};

inline std::vector<TestCase>& registry() {
    static std::vector<TestCase> tests;
    return tests;
}

struct Registrar {
    Registrar(std::string name, TestFn fn) {
        registry().push_back(TestCase{std::move(name), fn});
    }
};

inline int runAll() {
    int failed = 0;
    for (const auto& test : registry()) {
        try {
            test.fn();
            std::cout << "[pass] " << test.name << '\n';
        } catch (const std::exception& error) {
            ++failed;
            std::cerr << "[fail] " << test.name << ": " << error.what() << '\n';
        }
    }

    const int total = static_cast<int>(registry().size());
    std::cout << (total - failed) << '/' << total << " tests passed\n";
    return failed == 0 ? 0 : 1;
}

}  // namespace daw::test

#define TEST_CASE(name)                                                        \
    static void name();                                                        \
    [[maybe_unused]] static ::daw::test::Registrar test_registrar_##name(      \
        #name, &name);                                                         \
    static void name()

#define CHECK(condition)                                                       \
    do {                                                                       \
        if (!(condition)) {                                                    \
            throw ::daw::test::Failure(                                        \
                std::string(__FILE__) + ":" + std::to_string(__LINE__) +       \
                " CHECK failed: " #condition);                                 \
        }                                                                      \
    } while (0)
