#pragma once
#include <string>

// A calendar date, stored as three ints. We only need: parse "YYYY-MM-DD",
// compare, and count days between two dates (to spot gaps in the data).
struct Date {
    int year = 0, month = 0, day = 0;

    // Returns false if `text` is not a real calendar date in YYYY-MM-DD form.
    static bool parse(const std::string& text, Date& out);

    std::string toString() const;

    // Days since 1970-01-01. Lets us subtract dates to get a day count.
    long daysSinceEpoch() const;

    // The inverse of daysSinceEpoch(), and date arithmetic built on it.
    static Date fromDaysSinceEpoch(long days);
    Date plusDays(long n) const { return fromDaysSinceEpoch(daysSinceEpoch() + n); }
};

inline bool operator==(const Date& a, const Date& b) {
    return a.year == b.year && a.month == b.month && a.day == b.day;
}
inline bool operator<(const Date& a, const Date& b) {
    if (a.year != b.year) return a.year < b.year;
    if (a.month != b.month) return a.month < b.month;
    return a.day < b.day;
}
inline bool operator!=(const Date& a, const Date& b) { return !(a == b); }
inline bool operator>(const Date& a, const Date& b) { return b < a; }
inline bool operator<=(const Date& a, const Date& b) { return !(b < a); }
inline bool operator>=(const Date& a, const Date& b) { return !(a < b); }
