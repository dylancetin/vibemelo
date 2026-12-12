#include "TestKit.h"

int main (int argc, char** argv)
{
    const std::string filter = argc > 1 ? argv[1] : "";
    int ran = 0;
    for (auto& c : vmtest::cases())
    {
        if (! filter.empty() && c.name.find (filter) == std::string::npos) continue;
        const int before = vmtest::failures();
        std::printf ("[ RUN ] %s\n", c.name.c_str());
        c.fn();
        std::printf ("[ %s ] %s\n", vmtest::failures() == before ? " OK " : "FAIL", c.name.c_str());
        ++ran;
    }
    std::printf ("%d test(s), %d failure(s)\n", ran, vmtest::failures());
    return vmtest::failures() == 0 ? 0 : 1;
}
