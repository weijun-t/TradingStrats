#include "data_loader.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace {

[[noreturn]] void fail(const std::string& path, int line, const std::string& msg) {
    throw DataError(path + ":" + std::to_string(line) + ": " + msg);
}

std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::vector<std::string> split(const std::string& line) {
    std::vector<std::string> fields;
    std::stringstream ss(line);
    std::string f;
    while (std::getline(ss, f, ',')) fields.push_back(trim(f));
    if (!line.empty() && line.back() == ',') fields.push_back("");
    return fields;
}

// Strict number parse: whole field must be a finite number.
bool parseNumber(const std::string& s, double& out) {
    if (s.empty()) return false;
    char* end = nullptr;
    out = std::strtod(s.c_str(), &end);
    return end == s.c_str() + s.size() && std::isfinite(out);
}

// Reads the file, checks the header, and calls onRow(lineNumber, fields) for
// every non-empty data row.
template <typename RowFn>
void readCsv(const std::string& path, const std::vector<std::string>& header, RowFn onRow) {
    std::ifstream in(path);
    if (!in) throw DataError("cannot open file: " + path);

    std::string line;
    int lineNo = 0;
    bool sawHeader = false;
    while (std::getline(in, line)) {
        ++lineNo;
        if (lineNo == 1 && line.compare(0, 3, "\xEF\xBB\xBF") == 0) line.erase(0, 3);  // BOM
        if (!line.empty() && line.back() == '\r') line.pop_back();                      // CRLF
        if (trim(line).empty()) continue;

        auto fields = split(line);
        if (!sawHeader) {
            for (auto& f : fields) f = lower(f);
            if (fields != header) {
                std::string want;
                for (size_t i = 0; i < header.size(); ++i) want += (i ? "," : "") + header[i];
                fail(path, lineNo, "bad header, expected: " + want);
            }
            sawHeader = true;
            continue;
        }
        if (fields.size() != header.size())
            fail(path, lineNo, "expected " + std::to_string(header.size()) + " columns, got " +
                                   std::to_string(fields.size()));
        onRow(lineNo, fields);
    }
    if (!sawHeader) throw DataError(path + ": file is empty (no header)");
}

Date parseDateField(const std::string& path, int line, const std::string& text) {
    Date d;
    if (!Date::parse(text, d)) fail(path, line, "invalid date '" + text + "' (want YYYY-MM-DD)");
    return d;
}

double parseNumberField(const std::string& path, int line, const char* name, const std::string& text) {
    double v;
    if (!parseNumber(text, v)) fail(path, line, std::string("invalid number for ") + name + ": '" + text + "'");
    return v;
}

}  // namespace

BarsResult loadBars(const std::string& path, const GapOptions& gaps) {
    BarsResult result;
    std::vector<int> lineOfBar;  // source line of each bar, for warning messages

    readCsv(path, {"date", "open", "high", "low", "close"},
            [&](int line, const std::vector<std::string>& f) {
        Bar b;
        b.date = parseDateField(path, line, f[0]);
        b.open = parseNumberField(path, line, "open", f[1]);
        b.high = parseNumberField(path, line, "high", f[2]);
        b.low = parseNumberField(path, line, "low", f[3]);
        b.close = parseNumberField(path, line, "close", f[4]);

        if (b.open <= 0 || b.high <= 0 || b.low <= 0 || b.close <= 0)
            fail(path, line, "prices must be positive");
        if (b.high < b.low) fail(path, line, "high < low");
        // Extra sanity check: open and close should lie within [low, high]. This is a WARNING,
        // not an error: the official close is set in a closing auction that a data vendor's
        // intraday high/low may not include, so one odd row should not block a whole file.
        if (b.open > b.high || b.open < b.low || b.close > b.high || b.close < b.low)
            result.warnings.push_back(path + ":" + std::to_string(line) + ": " + b.date.toString() +
                                      " open/close outside the [low, high] range (kept as is)");

        if (!result.bars.empty()) {
            const Date& prev = result.bars.back().date;
            if (b.date == prev) fail(path, line, "duplicate date " + b.date.toString());
            if (b.date < prev)
                fail(path, line, "dates not sorted: " + b.date.toString() + " comes after " + prev.toString());
        }
        result.bars.push_back(b);
        lineOfBar.push_back(line);
    });

    // Gap checks run after loading, comparing each bar with the one before.
    for (size_t i = 1; i < result.bars.size(); ++i) {
        const Bar& a = result.bars[i - 1];
        const Bar& b = result.bars[i];
        long days = b.date.daysSinceEpoch() - a.date.daysSinceEpoch();
        if (days > gaps.maxCalendarDays)
            result.warnings.push_back(path + ":" + std::to_string(lineOfBar[i]) + ": " +
                                      std::to_string(days) + "-day gap between " + a.date.toString() +
                                      " and " + b.date.toString());
        double move = std::fabs(b.close / a.close - 1.0);
        if (move > gaps.maxCloseMove) {
            std::ostringstream os;
            os << path << ":" << lineOfBar[i] << ": close moved " << static_cast<int>(move * 100 + 0.5)
               << "% (" << a.close << " -> " << b.close << ") on " << b.date.toString()
               << " - check for a split or bad data";
            result.warnings.push_back(os.str());
        }
    }
    return result;
}

std::vector<Dividend> loadDividends(const std::string& path) {
    std::vector<Dividend> divs;
    readCsv(path, {"date", "amount"}, [&](int line, const std::vector<std::string>& f) {
        Dividend d;
        d.date = parseDateField(path, line, f[0]);
        d.amount = parseNumberField(path, line, "amount", f[1]);
        if (d.amount <= 0) fail(path, line, "dividend amount must be positive");
        if (!divs.empty()) {
            if (d.date == divs.back().date) fail(path, line, "duplicate date " + d.date.toString());
            if (d.date < divs.back().date) fail(path, line, "dates not sorted");
        }
        divs.push_back(d);
    });
    return divs;
}
