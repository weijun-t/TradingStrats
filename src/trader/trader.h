// The paper trader's decision logic. PURE LOGIC around an OrderGateway interface: it has no
// network code and no Tiger SDK, so every rule below is unit tested with a fake gateway
// (tests/test_trader.cpp). The real gateway is TigerPaperGateway (src/tiger/tiger_orders.cpp).
//
// One run = "look at the market after the close, decide, maybe send ONE order". It is meant to
// be run once each evening. The order is a market order that executes at the next open.
//
// The checks run in this order, and the first one that fails stops the run:
//   1. kill-switch file present            -> refuse
//   2. API does not confirm a PAPER acct   -> refuse
//   3. bars missing / stale / market open  -> refuse
//   4. ask Tiger for position + orders     -> refuse if unreadable
//   5. Strategy decides (same class as the backtester)
//   6. this signal already has an order    -> do nothing (never twice)
//   7. an order is still pending           -> do nothing
//   8. limits (max shares, orders per day) -> refuse
//   9. dry run prints the order; --send submits it
#pragma once
#include <functional>
#include <string>
#include <vector>

#include "bar.h"
#include "broker.h"
#include "strategy.h"
#include "tiger/tiger_reader.h"

struct TraderConfig {
    std::string dataSymbol = "D05.SI";    // symbol used to fetch daily bars
    std::string tradeSymbol = "D05.SI";   // symbol used for positions, orders and placing orders
    std::string currency = "SGD";
    StrategyConfig strategy;              // window, buffer, size (shares per order)
    int maxShares = 10;                   // never hold more than this
    int maxOrdersPerDay = 1;
    int staleDays = 5;                    // newest bar may be at most this many calendar days old
    std::string orderType = "MKT";        // only market orders are supported
    std::string timeInForce = "DAY";
    std::string killSwitchPath = "KILL_SWITCH";
    std::string journalPath = "logs/orders_journal.csv";
};

// Reads simple "key=value" lines ('#' starts a comment). Throws std::runtime_error naming the
// bad key. Unknown keys are errors, so a typo cannot silently change a limit.
TraderConfig loadTraderConfig(const std::string& path);

struct OrderRequest {
    std::string symbol;
    Side side = Side::Buy;
    long long quantity = 0;
    std::string mark;         // our tag on the order, see signalMark()
    std::string currency;
    std::string orderType;
    std::string timeInForce;
};

// Everything the trader needs from the broker side. Tiger implements it for real; tests use a fake.
// Every method may throw TigerError, and the trader treats that as "cannot continue safely".
class OrderGateway {
public:
    virtual ~OrderGateway() = default;
    virtual PaperCheck checkPaper() = 0;                                  // asks the API, never cached
    virtual long long position(const std::string& symbol) = 0;            // shares held, from Tiger
    virtual std::vector<TigerOrder> recentOrders(Date since) = 0;         // all states, from Tiger
    virtual std::vector<Bar> dailyBars(const std::string& symbol, Date from, Date to) = 0;
    virtual std::string placeOrder(const OrderRequest& request) = 0;      // returns Tiger's order id
};

// "Now" in Singapore time, passed in so tests can choose it.
struct Now {
    Date today;
    int minuteOfDay = 0;   // minutes since 00:00
};

// "D05.SI" and "d05" both become "D05": Tiger prints the same stock in different forms.
std::string normalizeSymbol(const std::string& symbol);

// The tag put on the order, one per (symbol, signal day, direction), e.g. "TS:D05.SI:20261230:B".
// Same signal -> same tag -> a second order for it is refused, even after a crash.
std::string signalMark(const std::string& symbol, Date signalDate, Side side);

// Order states that can no longer change. Anything else, including a status we do not know,
// counts as still active (the safe reading).
bool isTerminalStatus(const std::string& status);

// A small append-only file of "I am about to send / I sent this tag". It only ever BLOCKS orders
// (the position and orders themselves always come from Tiger). It exists for the one gap Tiger
// cannot cover: a crash or timeout after the order was sent but before Tiger lists it.
class OrderJournal {
public:
    explicit OrderJournal(std::string path) : path_(std::move(path)) {}
    bool hasMark(const std::string& mark) const;
    int distinctMarksOn(Date day) const;
    void append(Date day, const std::string& mark, const std::string& state, const std::string& detail);
    const std::string& path() const { return path_; }

private:
    std::string path_;
};

enum class Outcome {
    NoSignal,        // nothing to do today
    DryRun,          // would have sent an order, did not (default mode)
    Sent,            // order sent (or found at Tiger after a failed call)
    AlreadyHandled,  // this signal already has an order: nothing sent
    Pending,         // an earlier order is still open: nothing sent
    Refused,         // a safety check failed: nothing sent
    Uncertain        // an order may or may not exist: nothing more is sent, a person must look
};

struct RunReport {
    Outcome outcome = Outcome::Refused;
    std::string message;
    int exitCode() const;   // 0 ok, 1 refused, 3 uncertain
};

using LogFn = std::function<void(const std::string&)>;

// `send` false = dry run. `pause` is called between order-status lookups after a failed order call
// (main passes a real sleep, tests pass nothing).
RunReport runOnce(const TraderConfig& cfg, OrderGateway& gateway, OrderJournal& journal, const Now& now, bool send,
                  const LogFn& log, const std::function<void()>& pause = {});
