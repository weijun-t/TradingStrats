#pragma once
#include <stdexcept>
#include <string>
#include <vector>
#include "bar.h"

// Thrown when a CSV file is invalid. The message names the file and line.
// Design choice: bad data is an ERROR (we refuse to continue), while odd but
// possible data (e.g. a long gap) is a WARNING (we report it and carry on).
class DataError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

struct GapOptions {
    int maxCalendarDays = 5;       // flag gaps longer than this between bars
    double maxCloseMove = 0.20;    // flag close-to-close moves larger than 20%
};

struct BarsResult {
    std::vector<Bar> bars;
    std::vector<std::string> warnings;  // suspicious gaps / jumps
};

// CSV format: header `date,open,high,low,close`, then one row per day.
// Throws DataError on: bad header/number/date, duplicate or unsorted dates,
// non-positive prices, or high < low.
BarsResult loadBars(const std::string& path, const GapOptions& gaps = {});

// CSV format: header `date,amount`. Rows must be sorted with unique dates and
// amount > 0. Throws DataError otherwise.
std::vector<Dividend> loadDividends(const std::string& path);
