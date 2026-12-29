#include "bar_compare.h"
#include <algorithm>

// Both inputs are sorted by date (the loader guarantees it for CSVs; Tiger returns them in order
// and TigerReader sorts to be sure), so one merge pass is enough.
CompareResult compareBars(const std::vector<Bar>& a, const std::vector<Bar>& b) {
    CompareResult r;
    size_t i = 0, j = 0;
    while (i < a.size() || j < b.size()) {
        if (j == b.size() || (i < a.size() && a[i].date < b[j].date)) {
            r.onlyInA.push_back(a[i++].date);
        } else if (i == a.size() || b[j].date < a[i].date) {
            r.onlyInB.push_back(b[j++].date);
        } else {
            BarDiff d{a[i].date, a[i], b[j], a[i].close / b[j].close};
            r.matched.push_back(d);
            ++i;
            ++j;
        }
    }
    if (!r.matched.empty()) {
        r.minRatio = r.maxRatio = r.matched[0].closeRatio;
        for (const auto& d : r.matched) {
            r.minRatio = std::min(r.minRatio, d.closeRatio);
            r.maxRatio = std::max(r.maxRatio, d.closeRatio);
        }
    }
    return r;
}
