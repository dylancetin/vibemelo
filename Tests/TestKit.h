// Minimal test kit. Usage:
//   #include "TestKit.h"
//   VM_TEST("pitch detector finds A4") { CHECK(x > 0); CHECK_NEAR(hz, 440.0, 1.0); }
// One executable per test folder; run with an optional substring filter: ./vm_test_dsp "phase"
#pragma once
#include <cmath>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

namespace vmtest
{
struct Case { std::string name; std::function<void()> fn; };
inline std::vector<Case>& cases() { static std::vector<Case> c; return c; }
inline int& failures() { static int f = 0; return f; }
struct Registrar { Registrar (const char* n, std::function<void()> f) { cases().push_back ({ n, std::move (f) }); } };
inline void fail (const char* file, int line, const std::string& msg)
{
    ++failures();
    std::printf ("  FAIL %s:%d  %s\n", file, line, msg.c_str());
}
}

#define VM_CAT2(a, b) a##b
#define VM_CAT(a, b) VM_CAT2 (a, b)
#define VM_TEST(name) \
    static void VM_CAT (vmTestFn, __LINE__) (); \
    static vmtest::Registrar VM_CAT (vmTestReg, __LINE__) (name, VM_CAT (vmTestFn, __LINE__)); \
    static void VM_CAT (vmTestFn, __LINE__) ()

#define CHECK(cond) \
    do { if (! (cond)) vmtest::fail (__FILE__, __LINE__, #cond); } while (false)
#define CHECK_NEAR(a, b, tol) \
    do { const double vmA = double (a), vmB = double (b); \
         if (! (std::abs (vmA - vmB) <= double (tol))) \
             vmtest::fail (__FILE__, __LINE__, std::string (#a " ~= " #b "  got ") + std::to_string (vmA) + " vs " + std::to_string (vmB)); } while (false)
