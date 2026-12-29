// Compare two bar series (e.g. Tiger vs our CSV) date by date. Pure logic, no SDK.
#pragma once
#include <vector>
#include "bar.h"

struct BarDiff {
    Date date;
    Bar a;                 // first series (Tiger)
    Bar b;                 // second series (our CSV)
    double closeRatio = 0; // a.close / b.close
};

struct CompareResult {
    std::vector<BarDiff> matched;     // dates present in both
    std::vector<Date> onlyInA;
    std::vector<Date> onlyInB;
    // Spread of the close ratio over matched dates. If min and max are (nearly) equal, the two
    // series differ by one constant factor, i.e. a price-adjustment difference.
    double minRatio = 0;
    double maxRatio = 0;
};

CompareResult compareBars(const std::vector<Bar>& a, const std::vector<Bar>& b);
