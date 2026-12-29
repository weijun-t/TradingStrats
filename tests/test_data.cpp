// Each test writes a small CSV to a temp folder and checks the loader's reaction.
#include <filesystem>
#include <fstream>
#include <string>
#include "data_loader.h"
#include "test_util.h"

namespace fs = std::filesystem;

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

static void validBarsLoad() {
    SECTION("A valid bars file loads (also with Windows CRLF line endings)");
    auto r = loadBars(writeTemp("ok.csv", H + "2015-01-02,10,11,9,10.5\r\n2015-01-05,10.5,11,10,10.8\r\n"));
    EXPECT(r.bars.size() == 2, "2 rows loaded");
    EXPECT(r.bars[0].date.toString() == "2015-01-02", "first date parsed correctly");
    EXPECT(r.bars[1].close == 10.8, "close value parsed correctly");
    EXPECT(r.warnings.empty(), "no warnings for a normal Friday -> Monday step");
}

static void rejectsBadOrdering() {
    SECTION("Dates must be unique and sorted");
    EXPECT(barsRejected(H + "2015-01-02,10,11,9,10\n2015-01-02,10,11,9,10\n", "duplicate date"),
           "same date twice -> rejected as duplicate");
    EXPECT(barsRejected(H + "2015-01-05,10,11,9,10\n2015-01-02,10,11,9,10\n", "not sorted"),
           "later date before earlier date -> rejected as unsorted");
}

static void rejectsBadPrices() {
    SECTION("Prices must make sense");
    EXPECT(barsRejected(H + "2015-01-02,0,11,9,10\n", "positive"), "open = 0 -> rejected (non-positive)");
    EXPECT(barsRejected(H + "2015-01-02,10,11,-1,10\n", "positive"), "low = -1 -> rejected (non-positive)");
    EXPECT(barsRejected(H + "2015-01-02,10,9,11,10\n", "high < low"), "high 9 < low 11 -> rejected");
    auto odd = loadBars(writeTemp("odd.csv", H + "2015-01-02,12,11,9,10\n"));
    EXPECT(odd.bars.size() == 1 && odd.warnings.size() == 1 && odd.warnings[0].find("outside") != std::string::npos,
           "open 12 above high 11 -> row kept, but a WARNING is reported (not an error)");
}

static void rejectsMalformedRows() {
    SECTION("Malformed rows and headers");
    EXPECT(barsRejected(H + "2015-02-30,10,11,9,10\n", "invalid date"), "Feb 30 -> rejected (not a real date)");
    EXPECT(barsRejected(H + "2015-01-02,abc,11,9,10\n", "invalid number"), "open = 'abc' -> rejected");
    EXPECT(barsRejected(H + "2015-01-02,nan,11,9,10\n", "invalid number"), "open = 'nan' -> rejected");
    EXPECT(barsRejected(H + "2015-01-02,10,11,9\n", "columns"), "row with 4 columns instead of 5 -> rejected");
    EXPECT(barsRejected("date,open,high,low\n", "bad header"), "header missing 'close' -> rejected");
}

static void reportsGaps() {
    SECTION("Suspicious gaps are WARNINGS: reported, but loading continues");
    // 2015-01-02 -> 2015-01-20 is an 18-day gap; 10 -> 15 is a 50% move.
    auto r = loadBars(writeTemp("gap.csv", H + "2015-01-02,10,11,9,10\n2015-01-20,15,16,14,15\n"));
    EXPECT(r.bars.size() == 2, "both rows still loaded");
    EXPECT(r.warnings.size() == 2, "exactly 2 warnings");
    EXPECT(r.warnings[0].find("18-day gap") != std::string::npos, "warning 1: 18-day date gap");
    EXPECT(r.warnings[1].find("50%") != std::string::npos, "warning 2: 50% close-to-close move");
}

static void leapYearDates() {
    SECTION("Leap years");
    EXPECT(!barsRejected(H + "2016-02-29,10,11,9,10\n", "invalid date"), "2016-02-29 accepted (2016 is a leap year)");
    EXPECT(barsRejected(H + "2015-02-29,10,11,9,10\n", "invalid date"), "2015-02-29 rejected (2015 is not)");
}

static void dividends() {
    SECTION("Dividends file");
    auto d = loadDividends(writeTemp("dok.csv", "date,amount\n2015-02-05,0.2\n2015-05-06,0.22\n"));
    EXPECT(d.size() == 2 && d[1].amount == 0.22, "valid file loads 2 rows with correct amounts");
    EXPECT(divsRejected("date,amount\n2015-02-05,0.2\n2015-02-05,0.3\n", "duplicate"), "duplicate date -> rejected");
    EXPECT(divsRejected("date,amount\n2015-05-06,0.2\n2015-02-05,0.3\n", "not sorted"), "unsorted dates -> rejected");
    EXPECT(divsRejected("date,amount\n2015-02-05,0\n", "positive"), "amount 0 -> rejected");
}

static void missingFile() {
    SECTION("Missing file");
    bool threw = false;
    try { loadBars("definitely_not_a_file.csv"); } catch (const DataError&) { threw = true; }
    EXPECT(threw, "nonexistent path -> DataError");
}

int main() {
    validBarsLoad();
    rejectsBadOrdering();
    rejectsBadPrices();
    rejectsMalformedRows();
    reportsGaps();
    leapYearDates();
    dividends();
    missingFile();
    return testutil::finish();
}
