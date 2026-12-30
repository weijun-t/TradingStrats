#include "trader.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>

namespace fs = std::filesystem;

// ---------------------------------------------------------------- small helpers

std::string normalizeSymbol(const std::string& symbol) {
    std::string s;
    for (unsigned char c : symbol) s += static_cast<char>(std::toupper(c));
    const std::string suffix = ".SI";
    if (s.size() > suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0)
        s.erase(s.size() - suffix.size());
    return s;
}

std::string signalMark(const std::string& symbol, Date d, Side side) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%04d%02d%02d", d.year, d.month, d.day);
    return "TS:" + symbol + ":" + buf + ":" + (side == Side::Buy ? "B" : "S");
}

bool isTerminalStatus(const std::string& status) {
    return status == "Filled" || status == "Cancelled" || status == "Inactive" || status == "Invalid";
}

int RunReport::exitCode() const {
    switch (outcome) {
        case Outcome::Refused: return 1;
        case Outcome::Uncertain: return 3;
        default: return 0;
    }
}

// ---------------------------------------------------------------- config

TraderConfig loadTraderConfig(const std::string& path) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("cannot open trader config: " + path);
    TraderConfig c;
    bool sawData = false, sawTrade = false;   // the two symbols must be written down, never defaulted
    std::string line;
    int lineNo = 0;
    auto trim = [](std::string s) {
        size_t a = s.find_first_not_of(" \t\r");
        if (a == std::string::npos) return std::string();
        size_t b = s.find_last_not_of(" \t\r");
        return s.substr(a, b - a + 1);
    };
    while (std::getline(in, line)) {
        ++lineNo;
        line = trim(line);
        if (line.empty() || line[0] == '#') continue;
        size_t eq = line.find('=');
        if (eq == std::string::npos)
            throw std::runtime_error(path + ":" + std::to_string(lineNo) + ": expected key=value");
        std::string key = trim(line.substr(0, eq)), val = trim(line.substr(eq + 1));
        auto fail = [&](const char* why) {
            throw std::runtime_error(path + ":" + std::to_string(lineNo) + ": '" + key + "' " + why);
        };
        auto toInt = [&]() {
            try { size_t n = 0; int v = std::stoi(val, &n); if (n != val.size()) fail("must be a whole number"); return v; }
            catch (const std::logic_error&) { fail("must be a whole number"); }
            return 0;
        };
        if (key == "data_symbol") { c.dataSymbol = val; sawData = !val.empty(); }
        else if (key == "trade_symbol") { c.tradeSymbol = val; sawTrade = !val.empty(); }
        else if (key == "currency") c.currency = val;
        else if (key == "window") c.strategy.window = toInt();
        else if (key == "buffer") {
            try { size_t n = 0; c.strategy.buffer = std::stod(val, &n); if (n != val.size()) fail("must be a number"); }
            catch (const std::logic_error&) { fail("must be a number"); }
        }
        else if (key == "size") c.strategy.size = toInt();
        else if (key == "max_shares") c.maxShares = toInt();
        else if (key == "max_orders_per_day") c.maxOrdersPerDay = toInt();
        else if (key == "stale_days") c.staleDays = toInt();
        else if (key == "order_type") { if (val != "MKT") fail("only MKT (market order) is supported"); c.orderType = val; }
        else if (key == "time_in_force") c.timeInForce = val;
        else if (key == "kill_switch") c.killSwitchPath = val;
        else if (key == "journal") c.journalPath = val;
        else fail("is not a known setting");
    }
    if (!sawData || !sawTrade) throw std::runtime_error(path + ": data_symbol and trade_symbol are required");
    // These constructors validate window/buffer/size the same way the backtester does.
    (void)Strategy(c.strategy);
    if (c.maxShares < 1 || c.maxOrdersPerDay < 1 || c.staleDays < 1)
        throw std::runtime_error(path + ": max_shares, max_orders_per_day and stale_days must be at least 1");
    return c;
}

// ---------------------------------------------------------------- journal

namespace {
struct JournalLine { std::string day, mark, state; };

std::vector<JournalLine> readJournal(const std::string& path) {
    std::vector<JournalLine> out;
    std::ifstream in(path);
    std::string line;
    while (std::getline(in, line)) {
        std::stringstream ss(line);
        JournalLine j;
        std::getline(ss, j.day, ',');
        std::getline(ss, j.mark, ',');
        std::getline(ss, j.state, ',');
        if (!j.mark.empty()) out.push_back(j);
    }
    return out;
}
}  // namespace

bool OrderJournal::hasMark(const std::string& mark) const {
    for (const auto& j : readJournal(path_))
        if (j.mark == mark) return true;
    return false;
}

int OrderJournal::distinctMarksOn(Date day) const {
    std::set<std::string> marks;
    for (const auto& j : readJournal(path_))
        if (j.day == day.toString()) marks.insert(j.mark);
    return static_cast<int>(marks.size());
}

void OrderJournal::append(Date day, const std::string& mark, const std::string& state, const std::string& detail) {
    fs::path p(path_);
    if (p.has_parent_path()) fs::create_directories(p.parent_path());
    std::string clean = detail;
    for (char& c : clean) if (c == ',' || c == '\n' || c == '\r') c = ';';
    std::ofstream out(path_, std::ios::app);
    if (!out) throw std::runtime_error("cannot write the order journal: " + path_);
    out << day.toString() << ',' << mark << ',' << state << ',' << clean << '\n';
    out.flush();   // must reach the disk BEFORE the order is sent
    if (!out) throw std::runtime_error("cannot write the order journal: " + path_);
}

// ---------------------------------------------------------------- the run

namespace {
RunReport done(Outcome o, const std::string& msg, const LogFn& log) {
    log(msg);
    RunReport r;
    r.outcome = o;
    r.message = msg;
    return r;
}

std::string describe(const TigerOrder& o) {
    return o.action + " " + std::to_string(o.quantity) + " " + o.symbol + ", status " + o.status + ", filled " +
           std::to_string(o.filled) + "/" + std::to_string(o.quantity) + (o.reason.empty() ? "" : ", reason: " + o.reason);
}
}  // namespace

RunReport runOnce(const TraderConfig& cfg, OrderGateway& gw, OrderJournal& journal, const Now& now, bool send,
                  const LogFn& log, const std::function<void()>& pause) {
    log(std::string("run started: ") + now.today.toString() + ", " + cfg.tradeSymbol + (send ? ", --send" : ", dry run"));

    // 1. Kill switch: checked first and on every run, even a dry run.
    if (fs::exists(cfg.killSwitchPath))
        return done(Outcome::Refused, "REFUSED: kill-switch file exists (" + cfg.killSwitchPath + "). Delete it to allow orders again.", log);

    // 2. Paper account, confirmed by the API itself.
    try {
        PaperCheck pc = gw.checkPaper();
        if (!pc.confirmed) return done(Outcome::Refused, "REFUSED: cannot confirm this is a PAPER account (" + pc.reason + ")", log);
        log("paper account confirmed: " + pc.reason);
    } catch (const std::exception& e) {
        return done(Outcome::Refused, std::string("REFUSED: could not check the account type: ") + e.what(), log);
    }

    // 3. Market data: present, fresh, and from a finished session.
    std::vector<Bar> bars;
    try {
        bars = gw.dailyBars(cfg.dataSymbol, now.today.plusDays(-(2L * cfg.strategy.window + 60)), now.today);
    } catch (const std::exception& e) {
        return done(Outcome::Refused, std::string("REFUSED: could not read daily bars: ") + e.what(), log);
    }
    if (bars.empty()) return done(Outcome::Refused, "REFUSED: no daily bars returned for " + cfg.dataSymbol, log);
    for (size_t i = 0; i < bars.size(); ++i) {
        if (bars[i].close <= 0)
            return done(Outcome::Refused, "REFUSED: bad close price in the bars on " + bars[i].date.toString(), log);
        if (i > 0 && !(bars[i - 1].date < bars[i].date))
            return done(Outcome::Refused, "REFUSED: bars are not in strictly increasing date order at " + bars[i].date.toString(), log);
    }
    const Bar& last = bars.back();
    if (last.date > now.today)
        return done(Outcome::Refused, "REFUSED: newest bar (" + last.date.toString() + ") is in the future", log);
    long age = now.today.daysSinceEpoch() - last.date.daysSinceEpoch();
    if (age > cfg.staleDays)
        return done(Outcome::Refused, "REFUSED: stale data. Newest bar is " + last.date.toString() + ", " + std::to_string(age) +
                                          " days old (limit " + std::to_string(cfg.staleDays) + ")", log);
    // SGX closes at 17:00 and the closing auction finishes a few minutes later. A bar dated today
    // that is read before 17:30 could still be changing.
    if (last.date == now.today && now.minuteOfDay < 17 * 60 + 30)
        return done(Outcome::Refused, "REFUSED: today's bar may be incomplete (market not closed yet). Run after 17:30 Singapore time.", log);
    log("data ok: " + std::to_string(bars.size()) + " bars, newest " + last.date.toString() + " close " + std::to_string(last.close));
    if (age > 0 && last.date != now.today)
        log("note: no bar for today (holiday or weekend?). The signal below is for " + last.date.toString() + ".");

    // 4. Position and orders come from Tiger, never from a file of ours.
    long long position = 0;
    std::vector<TigerOrder> orders;
    try {
        position = gw.position(cfg.tradeSymbol);
        orders = gw.recentOrders(now.today.plusDays(-7));
    } catch (const std::exception& e) {
        return done(Outcome::Refused, std::string("REFUSED: could not read position/orders from Tiger: ") + e.what(), log);
    }
    log("position at Tiger: " + std::to_string(position) + " shares");
    const std::string want = normalizeSymbol(cfg.tradeSymbol);
    for (const auto& o : orders)
        if (normalizeSymbol(o.symbol) == want) log("order at Tiger: " + describe(o) + (o.mark.empty() ? "" : " [" + o.mark + "]"));

    // 5. The strategy. Same class as the backtester. It only needs closes; "holding" matters for
    //    the last day only, so earlier days pass false (their actions are ignored).
    if (static_cast<int>(bars.size()) < cfg.strategy.window)
        return done(Outcome::NoSignal, "no signal: only " + std::to_string(bars.size()) + " bars, the average needs " +
                                           std::to_string(cfg.strategy.window), log);
    Strategy strategy(cfg.strategy);
    Action action = Action::None;
    for (size_t i = 0; i < bars.size(); ++i) {
        bool lastBar = (i + 1 == bars.size());
        Action a = strategy.onClose(bars[i].close, lastBar ? position > 0 : false);
        if (lastBar) action = a;
    }
    if (action == Action::None)
        return done(Outcome::NoSignal, std::string("no signal for ") + last.date.toString() + " (holding " + std::to_string(position) + ")", log);

    const Side side = action == Action::Buy ? Side::Buy : Side::Sell;
    const long long qty = side == Side::Buy ? cfg.strategy.size : position;
    const std::string mark = signalMark(cfg.tradeSymbol, last.date, side);
    log(std::string("signal: ") + (side == Side::Buy ? "BUY " : "SELL ") + std::to_string(qty) + " " + cfg.tradeSymbol + ", tag " + mark);
    if (qty <= 0) return done(Outcome::Refused, "REFUSED: computed quantity is not positive", log);

    // 6. Never twice for the same signal: look at Tiger AND at our journal.
    for (const auto& o : orders)
        if (o.mark == mark)
            return done(Outcome::AlreadyHandled, "already handled: Tiger has an order for this signal (" + describe(o) + "). Nothing sent.", log);
    if (journal.hasMark(mark))
        return done(Outcome::AlreadyHandled,
                    "already handled: the journal (" + journal.path() + ") has an entry for this signal, but Tiger does not list the order. "
                    "Check Tiger. Nothing sent.", log);

    // 7. An earlier order for this stock that has not finished: wait for it.
    for (const auto& o : orders)
        if (normalizeSymbol(o.symbol) == want && !isTerminalStatus(o.status))
            return done(Outcome::Pending, "skipped: an earlier order is still open (" + describe(o) + "). Nothing sent.", log);

    // 8. Limits.
    if (side == Side::Buy) {
        if (cfg.strategy.size > cfg.maxShares)
            return done(Outcome::Refused, "REFUSED: order size " + std::to_string(cfg.strategy.size) + " is above max_shares " + std::to_string(cfg.maxShares), log);
        if (position + qty > cfg.maxShares)
            return done(Outcome::Refused, "REFUSED: holding " + std::to_string(position) + " + buying " + std::to_string(qty) +
                                              " would exceed max_shares " + std::to_string(cfg.maxShares), log);
    }
    std::set<std::string> todays;
    for (const auto& o : orders)
        if (o.mark.rfind("TS:", 0) == 0 && o.openDate == now.today) todays.insert(o.mark);
    // The journal covers orders Tiger does not list yet; count its entries for today too.
    int ordersToday = static_cast<int>(todays.size());
    int journalToday = journal.distinctMarksOn(now.today);
    ordersToday = std::max(ordersToday, journalToday);
    if (ordersToday >= cfg.maxOrdersPerDay)
        return done(Outcome::Refused, "REFUSED: " + std::to_string(ordersToday) + " order(s) already sent today, limit is " +
                                          std::to_string(cfg.maxOrdersPerDay), log);

    // 9. Dry run or send.
    OrderRequest req{cfg.tradeSymbol, side, qty, mark, cfg.currency, cfg.orderType, cfg.timeInForce};
    const std::string what = std::string(side == Side::Buy ? "BUY " : "SELL ") + std::to_string(qty) + " " + cfg.tradeSymbol + " (" +
                             cfg.orderType + ", " + cfg.timeInForce + "), tag " + mark;
    if (!send) return done(Outcome::DryRun, "DRY RUN: would send " + what + ". Nothing sent. Add --send to submit it.", log);

    // The journal line is written (and flushed) BEFORE the order leaves, so a crash cannot lose it.
    try {
        journal.append(now.today, mark, "INTENT", what);
    } catch (const std::exception& e) {
        return done(Outcome::Refused, std::string("REFUSED: could not write the order journal, so no order was sent: ") + e.what(), log);
    }
    log("sending: " + what);
    try {
        std::string id = gw.placeOrder(req);
        try {
            journal.append(now.today, mark, "SENT", "tiger id " + id);
        } catch (const std::exception& e) {
            // The order is out; the INTENT line already blocks a repeat, so a warning is enough.
            log(std::string("warning: could not record SENT in the journal: ") + e.what());
        }
        return done(Outcome::Sent, "SENT: " + what + ", Tiger order id " + id, log);
    } catch (const std::exception& e) {
        // The call failed or timed out. The order may still exist, so do NOT send again:
        // look it up by its tag, a few times, since Tiger may list it a moment later.
        log(std::string("order call failed: ") + e.what() + ". Not retrying. Checking whether the order exists at Tiger.");
        for (int attempt = 1; attempt <= 3; ++attempt) {
            if (attempt > 1 && pause) pause();
            try {
                for (const auto& o : gw.recentOrders(now.today.plusDays(-7)))
                    if (o.mark == mark) {
                        try { journal.append(now.today, mark, "FOUND", o.status); } catch (const std::exception&) {}
                        return done(Outcome::Sent, "SENT (the call reported an error, but Tiger has the order): " + describe(o), log);
                    }
            } catch (const std::exception& e2) {
                log(std::string("status lookup failed: ") + e2.what());
            }
        }
        try { journal.append(now.today, mark, "NOT_FOUND", e.what()); } catch (const std::exception&) {}
        return done(Outcome::Uncertain,
                    "UNCERTAIN: the order call failed and Tiger shows no order with tag " + mark + ". Nothing more will be sent for this signal. "
                    "Look at your orders in Tiger. If there is none and you want to try again, delete this tag's lines from " + journal.path() + ".", log);
    }
}
