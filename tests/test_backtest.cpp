#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include "backtester.h"
#include "test_util.h"

namespace fs = std::filesystem;

// ---------- helpers ----------
static Date day(int n) { return Date{2016, 3, n}; }  // 2016-03-01 + (n-1), n = 1..31

static Bar mkBar(Date d, double open, double close) {
    Bar b;
    b.date = d;
    b.open = open;
    b.close = close;
    b.high = std::max(open, close);
    b.low = std::min(open, close);
    return b;
}

static CostModel noCosts() {
    CostModel c;
    c.commissionRate = c.commissionMin = c.platformRate = c.platformMin = 0;
    c.tradingFeeRate = c.clearingFeeRate = c.gstRate = 0;
    return c;
}

// A tiny hand-checkable world: window 2, no buffer, 10 shares, 1% slippage, no fees.
static BacktestConfig tinyConfig() {
    BacktestConfig cfg;
    cfg.strategy = {2, 0.0, 10};
    cfg.costs = noCosts();
    cfg.slippage = 0.01;
    cfg.initialCash = 1000;
    cfg.tradeStart = day(1);
    return cfg;
}

//   day  open close   what happens
//    1    10    10    window not full yet
//    2    10    12    avg 11, close 12 > 11  -> Buy signal
//    3    13    14    BUY fills at open 13*1.01 = 13.13 (holding: no new signal)
//    4    14     9    avg 11.5, close 9 < 11.5 -> Sell signal
//    5     8     8    SELL fills at open 8*0.99 = 7.92
static std::vector<Bar> tinyBars() {
    return {mkBar(day(1), 10, 10), mkBar(day(2), 10, 12), mkBar(day(3), 13, 14),
            mkBar(day(4), 14, 9), mkBar(day(5), 8, 8)};
}

static std::string tempPath(const std::string& name) {
    return (fs::temp_directory_path() / ("tradingstrats_" + name)).string();
}

// ---------- tests ----------
static void costModel() {
    SECTION("Cost model (default fee schedule, GST 7%)");
    CostModel c;
    // S$200 order: commission max(0.06,0.99)=0.99, platform max(0.06,1.00)=1.00,
    // trading 0.015, clearing 0.065 -> 2.07, plus 7% GST -> 2.2149
    EXPECT(approx(c.orderCost(200), 2.2149), "S$200 order: minimums apply, total S$2.2149");
    c.gstRate = 0;
    // S$10,000: commission 3.00, platform 3.00, trading 0.75, clearing 3.25 -> 10.00
    EXPECT(approx(c.orderCost(10000), 10.0), "S$10,000 order (GST 0): percentages apply, total S$10.00");
    // S$3,300: 0.03% is exactly 0.99 (commission minimum), but the platform minimum is 1.00
    EXPECT(approx(c.orderCost(3300), 0.99 + 1.00 + 3300 * 0.0004), "S$3,300: commission 0.99, platform minimum 1.00, plus 0.04% of fees");
    CostModel g;
    g.gstRate = 0.09;
    EXPECT(approx(g.orderCost(200), 2.07 * 1.09), "GST rate is configurable (9%)");
}

static void simBrokerFills() {
    SECTION("SimBroker: fills at the open, with slippage and costs");
    SimBroker b(1000, CostModel{}, 0.0);
    b.placeOrder(Side::Buy, 10);
    auto f = b.executeAtOpen(mkBar(day(1), 20, 20));
    EXPECT(f && f->shares == 10 && approx(f->price, 20), "buy 10 fills at the open price 20 (no slippage)");
    EXPECT(approx(b.cash(), 1000 - 200 - 2.2149), "cash falls by S$200 plus S$2.2149 cost");
    EXPECT(b.position() == 10, "position is 10 shares");
    b.placeOrder(Side::Sell, 10);
    b.executeAtOpen(mkBar(day(2), 25, 25));
    // S$250: commission 0.99, platform 1.00, trading 0.01875, clearing 0.08125 = 2.09 x 1.07
    EXPECT(approx(b.cash(), 1000 - 200 - 2.2149 + 250 - 2.09 * 1.07), "sell at 25 adds S$250 minus its own cost");
    EXPECT(b.position() == 0, "position is flat again");

    SimBroker s(5000, noCosts(), 0.01);
    s.placeOrder(Side::Buy, 10);
    auto buy = s.executeAtOpen(mkBar(day(1), 100, 100));
    EXPECT(buy && approx(buy->price, 101), "slippage: buy at open 100 fills at 101 (worse for us)");
    s.placeOrder(Side::Sell, 10);
    auto sell = s.executeAtOpen(mkBar(day(2), 100, 100));
    EXPECT(sell && approx(sell->price, 99), "slippage: sell at open 100 fills at 99 (worse for us)");
}

static void simBrokerRejects() {
    SECTION("SimBroker: orders it cannot do are rejected, not faked");
    SimBroker poor(100, noCosts(), 0.0);
    poor.placeOrder(Side::Buy, 10);
    EXPECT(!poor.executeAtOpen(mkBar(day(1), 20, 20)).has_value(), "buy worth S$200 with S$100 cash -> no fill");
    EXPECT(poor.position() == 0 && approx(poor.cash(), 100), "cash and position unchanged");
    EXPECT(poor.rejections().size() == 1, "the rejection is recorded");

    SimBroker flat(1000, noCosts(), 0.0);
    flat.placeOrder(Side::Sell, 5);
    EXPECT(!flat.executeAtOpen(mkBar(day(1), 20, 20)).has_value(), "selling shares we do not own -> no fill");

    SimBroker one(1000, noCosts(), 0.0);
    one.placeOrder(Side::Buy, 1);
    bool threw = false;
    try { one.placeOrder(Side::Buy, 1); } catch (const std::logic_error&) { threw = true; }
    EXPECT(threw, "a second order while one is pending -> error");
}

static void fillsAtNextOpen() {
    SECTION("Backtest: signal on day D's close, fill at day D+1's open");
    BacktestResult r = runBacktest(tinyBars(), {}, tinyConfig());
    EXPECT(r.signals.size() == 5, "one signal record per trading day");
    EXPECT(r.signals[1].date == day(2) && r.signals[1].action == Action::Buy, "Buy signal on day 2");
    EXPECT(r.signals[3].date == day(4) && r.signals[3].action == Action::Sell, "Sell signal on day 4");
    EXPECT(r.trades.size() == 1, "one round-trip trade");
    const Trade& t = r.trades[0];
    EXPECT(t.entryDate == day(3), "bought on day 3 (the day AFTER the signal)");
    EXPECT(approx(t.entryPrice, 13.13), "buy price = day-3 open 13 x 1.01 slippage = 13.13");
    EXPECT(t.exitDate == day(5), "sold on day 5 (the day after the signal)");
    EXPECT(approx(t.exitPrice, 7.92), "sell price = day-5 open 8 x 0.99 slippage = 7.92");
    EXPECT(approx(t.netPnl, (7.92 - 13.13) * 10), "trade P&L = (7.92 - 13.13) x 10 = -52.10");
}

static void reportNumbers() {
    SECTION("Backtest: summary numbers on the same tiny example");
    BacktestResult r = runBacktest(tinyBars(), {}, tinyConfig());
    EXPECT(approx(r.finalEquity, 947.9), "final equity = 1000 - 131.30 + 79.20 = 947.90");
    EXPECT(approx(r.netProfit, -52.1), "net profit = -52.10");
    EXPECT(r.stats.count == 1 && r.stats.wins == 0 && approx(r.stats.winRate, 0), "1 trade, 0 wins, win rate 0%");
    EXPECT(approx(r.stats.avgLoss, -52.1) && approx(r.stats.avgWin, 0), "average loss -52.10, average win 0");
    // equity by day: 1000, 1000, 868.7+140=1008.7, 868.7+90=958.7, 947.9
    EXPECT(r.equity.size() == 5 && approx(r.equity[2].equity, 1008.7), "equity on day 3 = 1008.70");
    EXPECT(approx(r.maxDrawdown, 1008.7 - 947.9), "max drawdown = peak 1008.70 - trough 947.90 = 60.80");
    EXPECT(approx(r.maxInvested, 131.3), "most money invested at once = 10 shares x 13.13 = 131.30");
    EXPECT(approx(r.drawdownPctInvested, 60.8 / 131.3), "drawdown as % of the most invested = 60.80 / 131.30");
    EXPECT(approx(r.drawdownPctStartCash, 60.8 / 1000), "drawdown as % of starting cash = 60.80 / 1000");
    // buy-and-hold: buy at day-1 open 10 x 1.01 = 10.10 -> 101. At the last close 8 an exit would
    // sell at 8 x 0.99 = 7.92 -> 79.20, so profit = 899 + 79.20 - 1000
    EXPECT(approx(r.buyHold.profit, -21.8), "buy-and-hold: 10 shares at 10.10, valued at 8 less exit slippage -> -21.80");
}

static void tradeStatistics() {
    SECTION("Win rate, average win, average loss");
    std::vector<Trade> ts(5);
    ts[0].netPnl = 10;
    ts[1].netPnl = 20;
    ts[2].netPnl = -5;
    ts[3].netPnl = -15;
    ts[4].netPnl = 100;
    ts[4].open = true;  // unfinished: must be ignored
    TradeStats s = summarizeTrades(ts);
    EXPECT(s.count == 4, "4 closed trades counted (the open one is ignored)");
    EXPECT(s.wins == 2 && approx(s.winRate, 0.5), "2 wins -> win rate 50%");
    EXPECT(approx(s.avgWin, 15), "average win = (10 + 20) / 2 = 15");
    EXPECT(approx(s.avgLoss, -10), "average loss = (-5 + -15) / 2 = -10");
}

static void dividends() {
    SECTION("Dividends: credited only to shares held BEFORE the day's fill");
    // Shares are bought at the day-3 open and sold at the day-5 open.
    BacktestResult onHeld = runBacktest(tinyBars(), {{day(4), 0.5}}, tinyConfig());
    EXPECT(approx(onHeld.trades[0].dividends, 5.0), "ex-date day 4 (holding): 10 x 0.50 = S$5.00 credited");
    EXPECT(approx(onHeld.netProfit, -52.1 + 5.0), "net profit includes the dividend");
    EXPECT(approx(onHeld.trades[0].netPnl, -47.1), "trade P&L includes the dividend");
    EXPECT(approx(onHeld.buyHold.profit, -21.8 + 5.0), "buy-and-hold also receives it (held since day 1)");

    BacktestResult onBuyDay = runBacktest(tinyBars(), {{day(3), 1.0}}, tinyConfig());
    EXPECT(approx(onBuyDay.trades[0].dividends, 0), "ex-date = the day we BUY: nothing credited");
    EXPECT(approx(onBuyDay.buyHold.profit, -21.8 + 10.0), "buy-and-hold (held since day 1) still gets it");

    BacktestResult onSellDay = runBacktest(tinyBars(), {{day(5), 0.5}}, tinyConfig());
    EXPECT(approx(onSellDay.trades[0].dividends, 5.0), "ex-date = the day we SELL at the open: still credited");

    BacktestResult before = runBacktest(tinyBars(), {{day(1), 1.0}}, tinyConfig());
    EXPECT(approx(before.buyHold.profit, -21.8), "ex-date = buy-and-hold's first day: not credited");
}

static void warmupIsNotTraded() {
    SECTION("Warm-up bars feed the average but never trade");
    BacktestConfig cfg = tinyConfig();
    cfg.tradeStart = day(3);  // days 1-2 only warm up
    BacktestResult r = runBacktest(tinyBars(), {}, cfg);
    EXPECT(r.signals.size() == 3 && r.signals[0].date == day(3), "signals are recorded from the trade start only");
    EXPECT(r.trades.size() == 1, "one trade");
    EXPECT(r.trades[0].entryDate == day(4), "the day-2 Buy signal (warm-up) was ignored; first buy is day 4");
    EXPECT(r.trades[0].entryDate >= cfg.tradeStart, "no fill before the trade start");
    EXPECT(approx(r.trades[0].entryPrice, 14.14), "day-4 open 14 x 1.01 = 14.14");
}

static void openPositionAndRejections() {
    SECTION("Open position at the end, and rejected orders");
    std::vector<Bar> bars = {mkBar(day(1), 10, 10), mkBar(day(2), 10, 12), mkBar(day(3), 13, 14)};
    BacktestResult r = runBacktest(bars, {}, tinyConfig());
    EXPECT(r.trades.size() == 1 && r.trades[0].open, "bought on day 3, never sold -> reported as 'open'");
    EXPECT(r.stats.count == 0, "an open trade is not counted in win/loss statistics");
    // exit estimate: 10 shares x 14 x (1 - 1% slippage) = 138.60 (no fees in this world)
    EXPECT(approx(r.netProfit, 138.6 - 131.3), "net profit values the open position at the last close less exit slippage: 7.30");

    BacktestConfig poor = tinyConfig();
    poor.initialCash = 50;  // cannot afford 10 shares at 13.13
    BacktestResult p = runBacktest(bars, {}, poor);
    EXPECT(p.trades.empty(), "not enough cash -> no trade");
    bool reported = false;
    for (const auto& w : p.warnings) reported |= w.find("rejected") != std::string::npos;
    EXPECT(reported, "the rejection is reported as a warning");
}

static void testSetLock() {
    SECTION("2022+ is locked unless --unlock-test");
    std::vector<Bar> bars = tinyBars();
    bars.push_back(mkBar(Date{2022, 1, 3}, 8, 8));
    bool locked = false;
    try { runBacktest(bars, {}, tinyConfig()); } catch (const TestLockError&) { locked = true; }
    EXPECT(locked, "data containing a 2022 bar -> refused");

    BacktestConfig late = tinyConfig();
    late.tradeEnd = Date{2022, 6, 30};
    bool lockedEnd = false;
    try { runBacktest(tinyBars(), {}, late); } catch (const TestLockError&) { lockedEnd = true; }
    EXPECT(lockedEnd, "trade window reaching 2022 -> refused even if the data stops in 2016");

    BacktestConfig unlocked = tinyConfig();
    unlocked.unlockTest = true;
    unlocked.tradeEnd = Date{2022, 6, 30};
    bool ran = true;
    try { runBacktest(bars, {}, unlocked); } catch (const TestLockError&) { ran = false; }
    EXPECT(ran, "with unlockTest set, the same run is allowed");

    bool ok = true;
    try { runBacktest(tinyBars(), {}, tinyConfig()); } catch (const TestLockError&) { ok = false; }
    EXPECT(ok, "normal 2016-2021 style data is not blocked");

    std::string log = tempPath("unlock.log");
    fs::remove(log);
    logUnlockUse(log, "backtest --unlock-test");
    logUnlockUse(log, "backtest --unlock-test --window 100");
    std::ifstream in(log);
    std::string l1, l2, l3;
    std::getline(in, l1);
    std::getline(in, l2);
    EXPECT(!std::getline(in, l3), "two uses -> exactly two log lines (appended, not overwritten)");
    EXPECT(l1.find("--unlock-test used") != std::string::npos && l1.find("T") != std::string::npos,
           "a line has a timestamp and says the flag was used");
    EXPECT(l2.find("--window 100") != std::string::npos, "the log records the command line");
}

// A wavy price series with many signals; the "future" half is replaced in the second copy.
static std::vector<Bar> wavyBars(int n, int changeFrom, bool changeFuture) {
    std::vector<Bar> bars;
    double prev = 100;
    for (int i = 0; i < n; ++i) {
        double close = 100 + 20 * std::sin(i / 5.0) + (i % 3);
        if (changeFuture && i >= changeFrom) close = 300 - 2.0 * i + 15 * std::cos(i / 3.0);
        Bar b = mkBar(Date{2016, 1 + i / 28, 1 + i % 28}, prev, close);
        bars.push_back(b);
        prev = close;
    }
    if (changeFuture)  // opens of changed days must differ too, from the first changed day on
        for (int i = changeFrom; i < n; ++i) bars[i].open = bars[i].close * 1.01;
    return bars;
}

static void noLookahead() {
    SECTION("Changing FUTURE prices cannot change PAST signals, fills or equity");
    const int n = 120, k = 60;  // we edit everything after bar k
    std::vector<Bar> a = wavyBars(n, k + 1, false);
    std::vector<Bar> b = wavyBars(n, k + 1, true);
    std::vector<Dividend> da = {{a[10].date, 0.10}, {a[80].date, 0.10}};
    std::vector<Dividend> db = {{a[10].date, 0.10}, {a[80].date, 5.00}};  // future dividend changed

    BacktestConfig cfg;
    cfg.strategy = {5, 0.01, 10};
    cfg.slippage = 0.001;
    cfg.initialCash = 5000;
    cfg.tradeStart = a[0].date;
    cfg.tradeEnd = a.back().date;
    BacktestResult ra = runBacktest(a, da, cfg);
    BacktestResult rb = runBacktest(b, db, cfg);

    int realSignals = 0;
    bool signalsSame = true, equitySame = true;
    for (int i = 0; i <= k; ++i) {
        signalsSame &= ra.signals[i].date == rb.signals[i].date && ra.signals[i].action == rb.signals[i].action;
        equitySame &= approx(ra.equity[i].equity, rb.equity[i].equity);
        if (ra.signals[i].action != Action::None) ++realSignals;
    }
    EXPECT(realSignals >= 4, "the test is not vacuous: at least 4 real signals occur up to bar 60");
    EXPECT(signalsSame, "signals for bars 0..60 are identical in both runs");
    EXPECT(equitySame, "equity for bars 0..60 is identical in both runs");

    const Date cutoff = a[k].date;
    std::vector<Trade> ta, tb;
    for (const Trade& t : ra.trades) if (!t.open && t.exitDate <= cutoff) ta.push_back(t);
    for (const Trade& t : rb.trades) if (!t.open && t.exitDate <= cutoff) tb.push_back(t);
    bool tradesSame = ta.size() == tb.size() && !ta.empty();
    for (size_t i = 0; tradesSame && i < ta.size(); ++i)
        tradesSame = ta[i].entryDate == tb[i].entryDate && ta[i].exitDate == tb[i].exitDate &&
                     approx(ta[i].entryPrice, tb[i].entryPrice) &&
                     approx(ta[i].exitPrice, tb[i].exitPrice) && approx(ta[i].netPnl, tb[i].netPnl);
    EXPECT(tradesSame, "every trade finished by bar 60 is identical (dates, prices, P&L)");

    EXPECT(!approx(ra.finalEquity, rb.finalEquity), "sanity: the two futures really do end differently");
}

static void tradesCsv() {
    SECTION("Trades CSV");
    BacktestResult r = runBacktest(tinyBars(), {}, tinyConfig());
    std::string path = tempPath("trades.csv");
    writeTradesCsv(path, r.trades);
    std::ifstream in(path);
    std::string header, row, extra;
    std::getline(in, header);
    std::getline(in, row);
    EXPECT(header.rfind("entry_date,exit_date,shares", 0) == 0, "first line is the header");
    EXPECT(row.rfind("2016-03-03,2016-03-05,10.0000,13.1300,7.9200", 0) == 0, "row holds the entry/exit dates, shares and prices");
    EXPECT(row.find("closed") != std::string::npos, "row is marked 'closed'");
    EXPECT(!std::getline(in, extra), "one row per trade");
    bool threw = false;
    try { writeTradesCsv("no_such_dir/xyz/trades.csv", r.trades); } catch (const std::runtime_error&) { threw = true; }
    EXPECT(threw, "an unwritable path -> error, not silence");
}

static void openPositionDetails() {
    SECTION("Open position: entry date/price shown, valued after estimated exit costs");
    std::vector<Bar> bars = {mkBar(day(1), 10, 10), mkBar(day(2), 10, 12), mkBar(day(3), 13, 14)};
    BacktestResult r = runBacktest(bars, {}, tinyConfig());
    const Trade& o = r.trades.back();
    EXPECT(o.open && o.entryDate == day(3) && approx(o.entryPrice, 13.13), "open trade shows entry date 2016-03-03 and entry price 13.13");
    EXPECT(approx(o.exitPrice, 14), "it is valued at the last close, 14");
    EXPECT(approx(o.exitCost, 1.4), "estimated exit cost = 140.00 - 138.60 = 1.40 (the slippage; fees are zero here)");
    EXPECT(approx(r.estExitCost, 1.4), "the result reports that same estimated exit cost");
    EXPECT(approx(r.unrealisedPnl, 138.6 - 131.3) && approx(r.realisedPnl, 0), "all of the profit is unrealised: 7.30");

    // Same position with REAL fees: the estimate must include them.
    BacktestConfig withFees = tinyConfig();
    withFees.costs = CostModel{};
    BacktestResult f = runBacktest(bars, {}, withFees);
    const double sellValue = 10 * 14 * 0.99;
    EXPECT(approx(f.estExitCost, 140 - sellValue + CostModel{}.orderCost(sellValue)), "estimated exit cost = exit slippage + the exit order's fees");
    EXPECT(f.estExitCost > r.estExitCost, "with fees the estimate is larger");
}

static void pnlSplitAddsUp() {
    SECTION("Realised + unrealised + dividends = net profit (checked on many runs)");
    // Hand-checkable first.
    BacktestResult a = runBacktest(tinyBars(), {{day(4), 0.5}}, tinyConfig());
    EXPECT(approx(a.realisedPnl, -52.1) && approx(a.unrealisedPnl, 0) && approx(a.dividends, 5.0),
           "closed trade: realised -52.10, unrealised 0, dividends 5.00");
    EXPECT(approx(a.realisedPnl + a.unrealisedPnl + a.dividends, a.netProfit), "they add up to net profit (-47.10)");

    // Then lots of different runs with REAL fees, slippage, dividends and both sizing modes.
    // netProfit comes from the cash account; the three parts come from the trade list.
    int withOpen = 0, withClosed = 0, runs = 0;
    bool allAddUp = true, feesPositive = true;
    for (int n = 40; n <= 120; n += 5) {
        for (double tradeValue : {0.0, 1000.0}) {
            std::vector<Bar> bars = wavyBars(n, n, false);
            std::vector<Dividend> divs = {{bars[10].date, 0.05}, {bars[33].date, 0.07}, {bars[n - 3].date, 0.04}};
            BacktestConfig cfg;
            cfg.strategy = {5, 0.01, 10};
            cfg.slippage = 0.001;
            cfg.initialCash = tradeValue > 0 ? 2000 : 5000;
            cfg.tradeValue = tradeValue;
            cfg.tradeStart = bars[0].date;
            cfg.tradeEnd = bars.back().date;
            BacktestResult r = runBacktest(bars, divs, cfg);
            ++runs;
            allAddUp &= approx(r.realisedPnl + r.unrealisedPnl + r.dividends, r.netProfit, 1e-7);
            if (!r.trades.empty()) feesPositive &= r.feesPaid > 0;
            if (!r.trades.empty() && r.trades.back().open) ++withOpen;
            if (r.stats.count > 0) ++withClosed;
        }
    }
    EXPECT(allAddUp, ("all " + std::to_string(runs) + " runs: realised + unrealised + dividends == net profit").c_str());
    EXPECT(withOpen >= 3 && withClosed >= 3, "not vacuous: several runs end with an open position, and several have closed trades");
    EXPECT(feesPositive, "every run that traded paid some fees");
}

static void feesAndSizing() {
    SECTION("Total fees paid, and research sizing (S$ per trade, fractional shares)");
    BacktestConfig cfg = tinyConfig();
    cfg.costs = CostModel{};
    BacktestResult r = runBacktest(tinyBars(), {}, cfg);
    const CostModel cm;
    EXPECT(approx(r.feesPaid, cm.orderCost(131.3) + cm.orderCost(79.2)), "fees paid = the buy order's fees + the sell order's fees");
    EXPECT(approx(r.netProfit, -52.1 - r.feesPaid), "net profit = price result (-52.10) minus those fees");

    BacktestConfig v = tinyConfig();
    v.tradeValue = 100;  // S$100 per trade
    BacktestResult q = runBacktest(tinyBars(), {}, v);
    EXPECT(q.trades.size() == 1 && approx(q.trades[0].shares, 100 / 13.13), "buy sizes the order as S$100 / fill price 13.13 shares (fractional)");
    EXPECT(approx(q.trades[0].shares * q.trades[0].entryPrice, 100), "the amount invested is exactly S$100");
    EXPECT(approx(q.buyHold.shares, 100 / 10.1) && approx(q.buyHold.entryPrice, 10.1), "buy-and-hold also invests S$100, at the first day's open + slippage");
    EXPECT(q.buyHold.entryDate == day(1), "buy-and-hold enters on the first trading day");

    BacktestConfig poor = tinyConfig();
    poor.tradeValue = 100;
    poor.initialCash = 150;  // buy-and-hold uses 100, but the strategy's later buy would also need 100... still fine
    BacktestResult ok = runBacktest(tinyBars(), {}, poor);
    EXPECT(ok.skippedOrders == 0, "S$150 covers a S$100 trade: no skipped orders");
    poor.initialCash = 50;
    BacktestResult bad = runBacktest(tinyBars(), {}, poor);
    EXPECT(bad.skippedOrders >= 1 && bad.trades.empty(), "S$50 cannot fund a S$100 trade: the order is skipped and counted");
}

static void buyHoldReport() {
    SECTION("Buy-and-hold: entry, valuation after exit costs, drawdown");
    BacktestResult r = runBacktest(tinyBars(), {}, tinyConfig());
    const BuyHoldResult& b = r.buyHold;
    EXPECT(b.bought && b.entryDate == day(1) && approx(b.entryPrice, 10.1) && approx(b.shares, 10), "enters day 1, 10 shares at 10.10");
    EXPECT(approx(b.estExitCost, 80 - 79.2), "estimated exit cost = 80.00 - 79.20 = 0.80");
    // daily equity: 999, 1019, 1039, 989, 979 -> peak 1039, trough 979
    EXPECT(approx(b.maxDrawdown, 1039 - 979), "max drawdown = peak 1039 - trough 979 = 60");
    EXPECT(approx(b.maxInvested, 101), "amount invested = 10 x 10.10 = 101");
    EXPECT(approx(b.drawdownPctInvested, 60.0 / 101), "drawdown as % of the amount invested = 60 / 101");
}

static void runLog() {
    SECTION("Every run is appended to the run log");
    std::string path = tempPath("runs.csv");
    fs::remove(path);
    BacktestConfig cfg = tinyConfig();
    BacktestResult r = runBacktest(tinyBars(), {}, cfg);
    appendRunLog(path, "first, run", "data/x_bars.csv", "data/x_divs.csv", cfg, r);
    appendRunLog(path, "second run", "data/x_bars.csv", "data/x_divs.csv", cfg, r);
    std::ifstream in(path);
    std::vector<std::string> lines;
    for (std::string l; std::getline(in, l);) lines.push_back(l);
    EXPECT(lines.size() == 3, "two runs -> a header plus two rows (appended, not overwritten)");
    auto commas = [](const std::string& s) { return std::count(s.begin(), s.end(), ','); };
    EXPECT(lines.size() == 3 && commas(lines[0]) == commas(lines[1]) && commas(lines[1]) == commas(lines[2]),
           "every row has the same number of columns as the header (a comma in the label is made safe)");
    EXPECT(lines.size() == 3 && lines[1].find("first; run") != std::string::npos, "the label is recorded");
    EXPECT(lines.size() == 3 && lines[0].find("fees_paid") != std::string::npos && lines[0].find("bh_max_drawdown") != std::string::npos,
           "header includes fees and buy-and-hold drawdown");
    EXPECT(lines.size() == 3 && lines[1].find("-52.1000") != std::string::npos, "the row holds the net profit (-52.10)");
}

int main() {
    costModel();
    simBrokerFills();
    simBrokerRejects();
    fillsAtNextOpen();
    reportNumbers();
    tradeStatistics();
    dividends();
    warmupIsNotTraded();
    openPositionAndRejections();
    testSetLock();
    noLookahead();
    tradesCsv();
    openPositionDetails();
    pnlSplitAddsUp();
    feesAndSizing();
    buyHoldReport();
    runLog();
    return testutil::finish();
}
