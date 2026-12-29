#pragma once
// Tiny shared test helper (no framework to install).
//
//   SECTION("what this group is about");      prints a heading
//   EXPECT(condition, "what we are checking"); prints PASS/FAIL + the description
//
// A FAIL line also shows the C++ expression and the line number.
#include <iostream>

namespace testutil {
inline int& failures() { static int n = 0; return n; }
inline int& passes() { static int n = 0; return n; }

inline void report(bool ok, const char* desc, const char* expr, int line) {
    if (ok) {
        ++passes();
        std::cout << "  PASS  " << desc << "\n";
    } else {
        ++failures();
        std::cout << "  FAIL  " << desc << "\n"
                  << "          expression: " << expr << "   (line " << line << ")\n";
    }
}

inline int finish() {
    std::cout << "\n" << passes() << " passed, " << failures() << " failed\n";
    return failures() ? 1 : 0;
}
}  // namespace testutil

#define SECTION(title) std::cout << "\n== " << title << "\n"
#define EXPECT(cond, desc) testutil::report((cond), (desc), #cond, __LINE__)

#include <cmath>
// True if two numbers are equal apart from floating-point noise.
inline bool approx(double a, double b, double eps = 1e-9) { return std::fabs(a - b) <= eps; }
