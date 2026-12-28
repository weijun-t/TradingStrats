// Minimal test harness (no external framework, so nothing to install).
// Each test writes a small CSV to a temp folder and checks the loader's reaction.
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include "data_loader.h"

namespace fs = std::filesystem;
static int g_failures = 0;

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::cerr << "  FAILED line " << __LINE__ << ": " #cond "\n";         \
            ++g_failures;                                                        \
        }                                                                        \
    } while (0)

static std::string writeTemp(const std::string& name, const std::string& content) {
    fs::path p = fs::temp_directory_path() / ("tradingstrats_" + name);
    std::ofstream(p, std::ios::binary) << content;
    return p.string();
}

// True if loading `content` as bars throws DataError whose message has `needle`.
static bool barsRejected(const std::string& content, const std::string& needle) {
    try {
        loadBars(writeTemp("bars.csv", content));
    } catch (const DataError& e) {
        return std::string(e.what()).find(needle) != std::string::npos;
    }
    return false;
}

static bool divsRejected(const std::string& content, const std::string& needle) {
    try {
        loadDividends(writeTemp("divs.csv", content));
    } catch (const DataError& e) {
        return std::string(e.what()).find(needle) != std::string::npos;
    }
    return false;
}

static const std::string H = "date,open,high,low,close\n";

#define RUN(fn) do { std::cout << #fn << "\n"; fn(); } while (0)

void validBarsLoad() {
    auto r = loadBars(writeTemp("ok.csv", H + "2015-01-02,10,11,9,10.5\r\n2015-01-05,10.5,11,10,10.8\r\n"));
    CHECK(r.bars.size() == 2);
    CHECK(r.bars[0].date.toString() == "2015-01-02");
    CHECK(r.bars[1].close == 10.8);
    CHECK(r.warnings.empty());
}

void rejectsDuplicateDate() {
    CHECK(barsRejected(H + "2015-01-02,10,11,9,10\n2015-01-02,10,11,9,10\n", "duplicate date"));
}
void rejectsUnsorted() {
    CHECK(barsRejected(H + "2015-01-05,10,11,9,10\n2015-01-02,10,11,9,10\n", "not sorted"));
}
void rejectsNonPositivePrices() {
    CHECK(barsRejected(H + "2015-01-02,0,11,9,10\n", "positive"));
    CHECK(barsRejected(H + "2015-01-02,10,11,-1,10\n", "positive"));
}
void rejectsHighBelowLow() {
    CHECK(barsRejected(H + "2015-01-02,10,9,11,10\n", "high < low"));
}
void rejectsOpenCloseOutsideRange() {
    CHECK(barsRejected(H + "2015-01-02,12,11,9,10\n", "outside"));
}
void rejectsMalformedRows() {
    CHECK(barsRejected(H + "2015-02-30,10,11,9,10\n", "invalid date"));  // no Feb 30
    CHECK(barsRejected(H + "2015-01-02,abc,11,9,10\n", "invalid number"));
    CHECK(barsRejected(H + "2015-01-02,10,11,9\n", "columns"));
    CHECK(barsRejected("date,open,high,low\n", "bad header"));
    CHECK(barsRejected(H + "2015-01-02,nan,11,9,10\n", "invalid number"));
}

void reportsGaps() {
    // 2015-01-02 -> 2015-01-20 is an 18-day gap; 10 -> 15 is a 50% move.
    auto r = loadBars(writeTemp("gap.csv", H + "2015-01-02,10,11,9,10\n2015-01-20,15,16,14,15\n"));
    CHECK(r.bars.size() == 2);  // warnings do not stop loading
    CHECK(r.warnings.size() == 2);
    CHECK(r.warnings[0].find("18-day gap") != std::string::npos);
    CHECK(r.warnings[1].find("50%") != std::string::npos);
}

void normalWeekendIsNotAGap() {
    auto r = loadBars(writeTemp("wk.csv", H + "2015-01-02,10,11,9,10\n2015-01-05,10,11,9,10\n"));  // Fri->Mon
    CHECK(r.warnings.empty());
}

void leapYearDates() {
    // 2016 is a leap year, 2015 is not.
    CHECK(!barsRejected(H + "2016-02-29,10,11,9,10\n", "invalid date"));
    CHECK(barsRejected(H + "2015-02-29,10,11,9,10\n", "invalid date"));
}

void dividends() {
    auto d = loadDividends(writeTemp("dok.csv", "date,amount\n2015-02-05,0.2\n2015-05-06,0.22\n"));
    CHECK(d.size() == 2 && d[1].amount == 0.22);
    CHECK(divsRejected("date,amount\n2015-02-05,0.2\n2015-02-05,0.3\n", "duplicate"));
    CHECK(divsRejected("date,amount\n2015-05-06,0.2\n2015-02-05,0.3\n", "not sorted"));
    CHECK(divsRejected("date,amount\n2015-02-05,0\n", "positive"));
}

void missingFile() {
    bool threw = false;
    try { loadBars("definitely_not_a_file.csv"); } catch (const DataError&) { threw = true; }
    CHECK(threw);
}

int main() {
    RUN(validBarsLoad);
    RUN(rejectsDuplicateDate);
    RUN(rejectsUnsorted);
    RUN(rejectsNonPositivePrices);
    RUN(rejectsHighBelowLow);
    RUN(rejectsOpenCloseOutsideRange);
    RUN(rejectsMalformedRows);
    RUN(reportsGaps);
    RUN(normalWeekendIsNotAGap);
    RUN(leapYearDates);
    RUN(dividends);
    RUN(missingFile);
    if (g_failures) { std::cerr << g_failures << " check(s) FAILED\n"; return 1; }
    std::cout << "all tests passed\n";
    return 0;
}
