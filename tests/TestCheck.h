#pragma once

#include <cstdlib>
#include <iostream>

namespace test_support {

[[noreturn]] inline void check_failed(const char* expression,
                                      const char* file,
                                      int line) {
    std::cerr << file << ':' << line << ": CHECK failed: " << expression << '\n';
    std::exit(EXIT_FAILURE);
}

}  // namespace test_support

// Unlike assert(), CHECK always evaluates its expression, including with NDEBUG.
#define CHECK(expression)                                                   \
    do {                                                                    \
        if (!static_cast<bool>(expression)) {                                \
            test_support::check_failed(#expression, __FILE__, __LINE__);     \
        }                                                                   \
    } while (false)
