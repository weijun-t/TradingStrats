#include <stdexcept>
#include <string>
#include <vector>
#include "strategy.h"
#include "test_util.h"

// For readable test data we use a SMALL window: 4 closes and a 10% buffer.
// With closes 100,100,100,X the average (X included) is (300+X)/4, so:
//   BUY  when flat    and X > 1.1 * (300+X)/4  <=>  X > 113.793...
//   SELL when holding and X < 0.9 * (300+X)/4  <=>  X <  87.096...
static Strategy small() { return Strategy({4, 0.10, 10}); }

// Feed closes one by one; return the action after the LAST one.
static Action lastAfter(Strategy& s, std::vector<double> closes, bool holding) {
    Action a = Action::None;
    for (double c : closes) a = s.onClose(c, holding);
    return a;
}

static void noSignalBeforeWindowFull() {
    SECTION("Warm-up: no signal until 200 closes exist (default settings, flat)");
    Strategy s;  // window 200
    bool allNone = true;
    for (int i = 0; i < 198; ++i) allNone &= (s.onClose(100, false) == Action::None);
    EXPECT(allNone, "closes #1-#198 (all 100) -> None");
    EXPECT(s.onClose(1000, false) == Action::None,
           "close #199 jumps to 1000 -> still None (only 199 closes)");
    EXPECT(s.onClose(1000, false) == Action::Buy,
           "close #200 = 1000 -> Buy (window now full, price far above average)");

    SECTION("Warm-up: same rule when holding (default settings)");
    Strategy h;
    for (int i = 0; i < 198; ++i) h.onClose(100, true);
    EXPECT(h.onClose(1.0, true) == Action::None,
           "close #199 crashes to 1 -> still None (only 199 closes)");
    EXPECT(h.onClose(1.0, true) == Action::Sell,
           "close #200 = 1 -> Sell (window now full, price far below average)");
}

static void buyBoundary() {
    SECTION("Buy threshold when flat (closes 100,100,100,X; threshold is 113.793...)");
    Strategy a = small();
    EXPECT(lastAfter(a, {100, 100, 100, 113.79}, false) == Action::None,
           "X = 113.79 (just below the upper band) -> None");
    Strategy b = small();
    EXPECT(lastAfter(b, {100, 100, 100, 113.80}, false) == Action::Buy,
           "X = 113.80 (just above the upper band) -> Buy");
}

static void sellBoundary() {
    SECTION("Sell threshold when holding (closes 100,100,100,X; threshold is 87.096...)");
    Strategy a = small();
    EXPECT(lastAfter(a, {100, 100, 100, 87.10}, true) == Action::None,
           "X = 87.10 (just above the lower band) -> None");
    Strategy b = small();
    EXPECT(lastAfter(b, {100, 100, 100, 87.09}, true) == Action::Sell,
           "X = 87.09 (just below the lower band) -> Sell");
}

static void exactlyOnTheBandDoesNothing() {
    SECTION("Strict comparison: a close exactly equal to the band does nothing");
    // Window 1 and buffer 0: the average IS the close, so close == band exactly.
    Strategy s({1, 0.0, 10});
    EXPECT(s.onClose(100, false) == Action::None, "flat, close == upper band -> None (not Buy)");
    EXPECT(s.onClose(100, true) == Action::None, "holding, close == lower band -> None (not Sell)");
}

static void flatVersusHolding() {
    SECTION("Flat vs holding (far outside the band)");
    Strategy a = small();
    EXPECT(lastAfter(a, {100, 100, 100, 130}, false) == Action::Buy, "flat + price far ABOVE -> Buy");
    Strategy b = small();
    EXPECT(lastAfter(b, {100, 100, 100, 130}, true) == Action::None,
           "holding + price far ABOVE -> None (no double buy)");
    Strategy c = small();
    EXPECT(lastAfter(c, {100, 100, 100, 70}, true) == Action::Sell, "holding + price far BELOW -> Sell");
    Strategy d = small();
    EXPECT(lastAfter(d, {100, 100, 100, 70}, false) == Action::None,
           "flat + price far BELOW -> None (no short selling)");
}

static void insideBandDoesNothing() {
    SECTION("Inside the buffer band");
    Strategy a = small();
    EXPECT(lastAfter(a, {100, 100, 100, 105}, false) == Action::None, "flat, price a bit above average -> None");
    Strategy b = small();
    EXPECT(lastAfter(b, {100, 100, 100, 95}, true) == Action::None, "holding, price a bit below average -> None");
}

static void averageIncludesTodaysCloseAndSlides() {
    SECTION("The average includes today's close and slides forward (window 2, buffer 0)");
    Strategy s({2, 0.0, 10});
    EXPECT(s.onClose(10, false) == Action::None, "close 10 -> None (only 1 close, warming up)");
    EXPECT(s.onClose(20, false) == Action::Buy,
           "close 20 -> Buy: average of (10,20) = 15, and 20 > 15 (today counts)");
    EXPECT(s.onClose(5, true) == Action::Sell,
           "close 5 -> Sell: the 10 dropped out, average of (20,5) = 12.5, and 5 < 12.5");
}

static void configIsUsed() {
    SECTION("Window, buffer and size are configurable");
    Strategy s({3, 0.5, 25});
    EXPECT(s.config().window == 3 && s.config().size == 25, "config() returns window=3, size=25");
    EXPECT(lastAfter(s, {100, 100, 160}, false) == Action::None,
           "50% buffer: avg 120, upper band 180, so 160 is NOT a Buy even though 160 > 120");
}

static void rejectsBadConfig() {
    SECTION("Invalid settings are rejected");
    auto throws = [](StrategyConfig c) {
        try { Strategy s(c); } catch (const std::invalid_argument&) { return true; }
        return false;
    };
    EXPECT(throws({0, 0.01, 10}), "window = 0 throws");
    EXPECT(throws({200, -0.1, 10}), "negative buffer throws");
    EXPECT(throws({200, 0.01, 0}), "size = 0 throws");
}

static void sameInputsSameOutputs() {
    SECTION("Deterministic: pure logic, no hidden state");
    Strategy a = small(), b = small();
    bool same = true;
    for (double c : {100.0, 101.0, 99.0, 120.0, 80.0, 100.0})
        same &= (a.onClose(c, false) == b.onClose(c, false));
    EXPECT(same, "two fresh strategies fed identical closes give identical actions");
}

int main() {
    noSignalBeforeWindowFull();
    buyBoundary();
    sellBoundary();
    exactlyOnTheBandDoesNothing();
    flatVersusHolding();
    insideBandDoesNothing();
    averageIncludesTodaysCloseAndSlides();
    configIsUsed();
    rejectsBadConfig();
    sameInputsSameOutputs();
    return testutil::finish();
}
