#pragma once
#include "date.h"

// One trading day of price data.
struct Bar {
    Date date;
    double open = 0, high = 0, low = 0, close = 0;
};

// A cash dividend. `date` is the ex-dividend date; `amount` is per share (S$).
struct Dividend {
    Date date;
    double amount = 0;
};
