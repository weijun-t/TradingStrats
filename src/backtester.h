#pragma once
#include <stdexcept>
#include <string>
#include <vector>
#include "bar.h"
#include "costs.h"
#include "sim_broker.h"
#include "strategy.h"

// The data from this date on is the locked TEST set. Running on it needs --unlock-test.
inline Date testSetStart() { return Date{2022, 1, 1}; }

class TestLockError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

struct BacktestConfig {
    StrategyConfig strategy;           // window, buffer, size
    CostModel costs;
    double slippage = 0.0005;          // 0.05% worse than the open, each way
    double initialCash = 1000.0;       // S$
    Date tradeStart{2016, 1, 1};       // bars before this only warm up the average
    Date tradeEnd{2021, 12, 31};
    bool unlockTest = false;
    // RESEARCH MODE: if > 0, every buy (and buy-and-hold) invests this many S$ with
    // fractional shares, and strategy.size is ignored. 0 = normal whole-share sizing.
    double tradeValue = 0.0;
};

// One round trip: a buy and the sell that closed it.
struct Trade {
    Date entryDate, exitDate;
    double shares = 0;
    double entryPrice = 0, exitPrice = 0;  // include slippage (for an open trade: the last close)
    double entryCost = 0, exitCost = 0;    // fees + GST (for an open trade: ESTIMATED slippage + fees of selling)
    double dividends = 0;                  // received while holding
    double netPnl = 0;                     // after all costs, with dividends
    bool open = false;  // still held at the end, valued at the last close less estimated exit costs
};

struct SignalRecord {
    Date date;
    Action action;
};

struct EquityPoint {
    Date date;
    double equity;  // cash + shares x close
};

struct TradeStats {
    int count = 0;  // CLOSED trades only
    int wins = 0;
    double winRate = 0;  // 0..1
    double avgWin = 0;   // average net pnl of winning trades (S$)
    double avgLoss = 0;  // average net pnl of losing trades (S$, negative)
};

// The benchmark: invest once on the first trading day, never sell.
struct BuyHoldResult {
    bool bought = false;
    Date entryDate;
    double entryPrice = 0, shares = 0;
    double entryCost = 0;        // fees paid when buying
    double estExitCost = 0;      // estimated slippage + fees of selling at the final close
    double dividends = 0;
    double profit = 0;           // final value after estExitCost, minus starting cash
    double maxDrawdown = 0;      // S$
    double maxInvested = 0;      // S$ actually put in (shares x price + entry fee)
    double drawdownPctInvested = 0;  // maxDrawdown / maxInvested
};

struct BacktestResult {
    std::vector<Trade> trades;
    std::vector<SignalRecord> signals;  // one per trading-window day
    std::vector<EquityPoint> equity;    // one per trading-window day
    TradeStats stats;

    // netProfit = realisedPnl + unrealisedPnl + dividends   (always; there is a test for it)
    //   realisedPnl   closed trades: price gain minus all fees (dividends NOT included)
    //   unrealisedPnl open position: (last close - entry price) x shares, minus its entry
    //                 fees and the estimated exit costs (dividends NOT included)
    //   dividends     every dividend received
    // netProfit is computed separately from the cash balance, so the test compares two
    // independent calculations.
    double netProfit = 0;
    double realisedPnl = 0;
    double unrealisedPnl = 0;
    double dividends = 0;
    double finalEquity = 0;     // cash + open position valued after estimated exit costs
    double feesPaid = 0;        // fees + GST actually paid on every fill (excludes the estimated exit)
    double estExitCost = 0;     // estimated cost of closing a position still open at the end

    double maxDrawdown = 0;     // S$, biggest peak-to-trough fall of daily equity
    double maxInvested = 0;     // the largest amount ever put into one position (price + entry fee)
    double drawdownPctInvested = 0;   // maxDrawdown / maxInvested
    double drawdownPctStartCash = 0;  // maxDrawdown / initial cash
    int skippedOrders = 0;      // orders rejected (e.g. not enough cash)

    BuyHoldResult buyHold;
    std::vector<std::string> warnings;  // rejected orders, short warm-up, ...
};

// Throws TestLockError if the run touches 2022+ data without cfg.unlockTest.
void enforceTestLock(const std::vector<Bar>& bars, const BacktestConfig& cfg);

// Appends one line to `logPath` recording that --unlock-test was used.
void logUnlockUse(const std::string& logPath, const std::string& commandLine);

// Win rate / average win / average loss over the closed trades in `trades`.
TradeStats summarizeTrades(const std::vector<Trade>& trades);

// Runs the strategy one day at a time over `bars` (sorted, validated).
BacktestResult runBacktest(const std::vector<Bar>& bars, const std::vector<Dividend>& dividends,
                           const BacktestConfig& cfg);

// Writes one row per trade. Throws std::runtime_error if the file can't be written.
void writeTradesCsv(const std::string& path, const std::vector<Trade>& trades);

// Appends one CSV row describing a finished run (writing the header first if the file is
// new). Every run goes through this, so the log is a complete history. `label` is free text.
void appendRunLog(const std::string& logPath, const std::string& label, const std::string& barsFile,
                  const std::string& dividendsFile, const BacktestConfig& cfg, const BacktestResult& r);
