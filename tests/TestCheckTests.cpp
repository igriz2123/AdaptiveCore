#include "TestCheck.h"

#include <string>

#ifndef NDEBUG
#error This target must exercise CHECK with standard assertions disabled.
#endif

int main(int argc, char* argv[]) {
    if (argc == 2 && std::string(argv[1]) == "--fail") {
        CHECK(2 + 2 == 5);
        return 0;
    }

    int evaluations = 0;
    CHECK(++evaluations == 1);
    CHECK(evaluations == 1);
    if (true)
        CHECK(true);
    else
        CHECK(false);
    return 0;
}
