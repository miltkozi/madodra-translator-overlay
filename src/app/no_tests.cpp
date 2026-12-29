#include "config.h"

namespace md {
int tests(std::span<const Str>) {
    output(L"Self-tests are built separately in MadodraTests.exe (--self-test).");
    return 1;
}
}
