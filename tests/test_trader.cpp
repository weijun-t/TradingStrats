// Tests for the paper trader's decision logic, using a FAKE gateway (no network, no Tiger).
// The fake records every order it is asked to send, so tests can check "was an order sent?".
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "backtester.h"
#include "trader/trader.h"
#include "test_util.h"

namespace fs = std::filesystem;

// ---------------------------------------------------------------- the fake broker side

struct FakeGateway : OrderGateway {
    PaperCheck paper{true, "fake: accountType = PAPER"};
    bool paperThrows = false, positionThrows = false, ordersThrow = false, barsThrow = false;
    long long pos = 0;
    std::vector<TigerOrder> orders;      // what "Tiger" says it has
    std::vector<Bar> bars;
    bool placeThrows = false;            // simulate a timeout / error on the order call
    bool orderExistsAfterThrow = false;  // ... and whether the order reached Tiger anyway
    Date today;
    std::vector<OrderRequest> placed;    // every order we were asked to send
    int paperChecks = 0;

    PaperCheck checkPaper() override {
        ++paperChecks;
        if (paperThrows) throw TigerError("network down");
        return paper;
    }
    long long position(const std::string&) override {
        if (positionThrows) throw TigerError("position unreadable");
        return pos;
    }
    std::vector<TigerOrder> recentOrders(Date) override {
        if (ordersThrow) throw TigerError("orders unreadable");
        return orders;
    }
    std::vector<Bar> dailyBars(const std::string&, Date, Date) override {
        if (barsThrow) throw TigerError("bars unreadable");
        return bars;
    }
    std::string placeOrder(const OrderRequest& r) override {
        placed.push_back(r);
        TigerOrder o;
        o.id = "9" + std::to_string(placed.size());
        o.symbol = "D05";
        o.action = r.side == Side::Buy ? "BUY" : "SELL";
        o.quantity = r.quantity;
        o.status = "Submitted";
        o.mark = r.mark;
        o.openDate = today;
        if (placeThrows) {
            if (orderExistsAfterThrow) orders.push_back(o);
            throw TigerError("timeout");
        }
        orders.push_back(o);
        return o.id;
    }
};

// ---------------------------------------------------------------- helpers

static const Date kToday{2026, 12, 30};
static const Now kEvening{kToday, 18 * 60};   // 18:00 Singapore time, after the close

static std::vector<Bar> makeBars(const std::vector<double>& closes, Date lastDate) {
    std::vector<Bar> v;
    for (size_t i = 0; i < closes.size(); ++i) {
        Bar b;
        b.date = lastDate.plusDays(-static_cast<long>(closes.size() - 1 - i));
        b.open = b.high = b.low = b.close = closes[i];
        v.push_back(b);
    }
    return v;
}

// Window 5, buffer 1%: [10,10,10,10,11] -> average 10.2, 11 > 10.302 -> BUY (when flat).
static const std::vector<double> kBuyCloses = {10, 10, 10, 10, 11};
// [10,10,10,10,9] -> average 9.8, 9 < 9.702 -> SELL (when holding).
static const std::vector<double> kSellCloses = {10, 10, 10, 10, 9};
static const std::vector<double> kFlatCloses = {10, 10, 10, 10, 10};

struct World {
    fs::path dir;
    TraderConfig cfg;
    FakeGateway gw;
    std::vector<std::string> lines;

    explicit World(const std::string& name) {
        dir = fs::temp_directory_path() / ("tradingstrats_trader_" + name);
        fs::remove_all(dir);
        fs::create_directories(dir);
        cfg.strategy.window = 5;
        cfg.strategy.buffer = 0.01;
        cfg.strategy.size = 10;
        cfg.killSwitchPath = (dir / "KILL_SWITCH").string();
        cfg.journalPath = (dir / "journal.csv").string();
        gw.today = kToday;
        gw.bars = makeBars(kBuyCloses, kToday);
    }
    ~World() { fs::remove_all(dir); }

    RunReport run(bool send, const Now& now = kEvening) {
        OrderJournal journal(cfg.journalPath);
        return runOnce(cfg, gw, journal, now, send, [this](const std::string& s) { lines.push_back(s); }, [] {});
    }
    bool logHas(const std::string& text) const {
        for (const auto& l : lines)
            if (l.find(text) != std::string::npos) return true;
        return false;
    }
};

static TigerOrder order(const std::string& symbol, const std::string& action, const std::string& status,
                        const std::string& mark, Date opened) {
    TigerOrder o;
    o.id = "1";
    o.symbol = symbol;
    o.action = action;
    o.quantity = 10;
    o.status = status;
    o.mark = mark;
    o.openDate = opened;
    return o;
}

// ---------------------------------------------------------------- tests

static void basics() {
    SECTION("Tags, symbols, statuses");
    EXPECT(signalMark("D05.SI", Date{2026, 12, 30}, Side::Buy) == "TS:D05.SI:20261230:B", "buy tag = TS:<symbol>:<date>:B");
    EXPECT(signalMark("D05.SI", Date{2026, 12, 30}, Side::Sell) == "TS:D05.SI:20261230:S", "sell tag ends in :S");
    EXPECT(signalMark("D05.SI", Date{2026, 12, 30}, Side::Buy).size() <= 20, "tag is short (20 characters or less)");
    EXPECT(normalizeSymbol("D05.SI") == "D05" && normalizeSymbol("d05") == "D05", "D05.SI and d05 both normalise to D05");
    EXPECT(isTerminalStatus("Filled") && isTerminalStatus("Cancelled") && isTerminalStatus("Inactive") && isTerminalStatus("Invalid"),
           "Filled/Cancelled/Inactive/Invalid are finished states");
    EXPECT(!isTerminalStatus("Submitted") && !isTerminalStatus("PartiallyFilled") && !isTerminalStatus("PendingNew"),
           "Submitted/PartiallyFilled/PendingNew are still active");
    EXPECT(!isTerminalStatus("SomethingNew"), "an unknown status counts as still active (safe reading)");
    EXPECT((Date::fromDaysSinceEpoch(Date{2026, 12, 30}.daysSinceEpoch()) == Date{2026, 12, 30}), "date <-> day-number round trip");
    EXPECT((Date{2026, 1, 2}.plusDays(-3) == Date{2025, 12, 30}), "plusDays crosses a year boundary");
}

static void signalsAndDryRun() {
    SECTION("No signal, dry run, and sending");
    {
        World w("flat");
        w.gw.bars = makeBars(kFlatCloses, kToday);
        RunReport r = w.run(true);
        EXPECT(r.outcome == Outcome::NoSignal && w.gw.placed.empty(), "flat prices -> no signal, no order (even with --send)");
    }
    {
        World w("dry");
        RunReport r = w.run(false);
        EXPECT(r.outcome == Outcome::DryRun, "buy signal without --send -> dry run");
        EXPECT(w.gw.placed.empty(), "dry run: NO order was sent");
        EXPECT(!fs::exists(w.cfg.journalPath), "dry run: nothing written to the journal");
        EXPECT(w.logHas("DRY RUN: would send BUY 10"), "dry run prints the order it would send");
    }
    {
        World w("send");
        RunReport r = w.run(true);
        EXPECT(r.outcome == Outcome::Sent && r.exitCode() == 0, "buy signal with --send -> sent");
        EXPECT(w.gw.placed.size() == 1, "exactly one order sent");
        EXPECT(w.gw.placed[0].side == Side::Buy && w.gw.placed[0].quantity == 10, "BUY 10 shares");
        EXPECT(w.gw.placed[0].mark == "TS:D05.SI:20261230:B", "order carries the signal tag");
        EXPECT(w.gw.placed[0].orderType == "MKT" && w.gw.placed[0].timeInForce == "DAY", "market order, DAY");
        OrderJournal j(w.cfg.journalPath);
        EXPECT(j.hasMark("TS:D05.SI:20261230:B"), "the tag is in the journal");
    }
    {
        World w("sell");
        w.gw.bars = makeBars(kSellCloses, kToday);
        w.gw.pos = 10;
        RunReport r = w.run(true);
        EXPECT(r.outcome == Outcome::Sent && w.gw.placed.size() == 1 && w.gw.placed[0].side == Side::Sell &&
                   w.gw.placed[0].quantity == 10,
               "holding 10 and the price breaks down -> SELL 10");
    }
    {
        World w("partial");
        w.gw.bars = makeBars(kSellCloses, kToday);
        w.gw.pos = 3;   // e.g. an earlier buy only partly filled
        w.run(true);
        EXPECT(w.gw.placed.size() == 1 && w.gw.placed[0].quantity == 3, "holding only 3 (partial fill earlier) -> SELL 3, the real position");
    }
    {
        World w("holding");
        w.gw.pos = 10;   // buy signal but we already hold it
        RunReport r = w.run(true);
        EXPECT(r.outcome == Outcome::NoSignal && w.gw.placed.empty(), "already holding -> a buy signal does not buy again");
    }
}

static void neverTwice() {
    SECTION("Never submit twice for the same signal");
    {
        World w("twice");
        w.run(true);
        RunReport r2 = w.run(true);
        EXPECT(r2.outcome == Outcome::AlreadyHandled, "second run, same signal -> already handled");
        EXPECT(w.gw.placed.size() == 1, "still exactly one order in total");
    }
    {
        World w("restart_tiger");
        w.run(true);
        fs::remove(w.cfg.journalPath);   // simulate a lost journal: Tiger still lists the order
        RunReport r = w.run(true);
        EXPECT(r.outcome == Outcome::AlreadyHandled && w.gw.placed.size() == 1,
               "journal lost but Tiger lists the tagged order -> still not sent again");
    }
    {
        World w("restart_journal");
        w.run(true);
        w.gw.orders.clear();   // simulate Tiger not listing the order yet
        RunReport r = w.run(true);
        EXPECT(r.outcome == Outcome::AlreadyHandled && w.gw.placed.size() == 1,
               "Tiger does not list the order yet but the journal has the tag -> not sent again");
    }
    {
        World w("rejected_before");
        w.gw.orders.push_back(order("D05", "BUY", "Inactive", "TS:D05.SI:20261230:B", kToday));
        RunReport r = w.run(true);
        EXPECT(r.outcome == Outcome::AlreadyHandled && w.gw.placed.empty(),
               "an earlier order for this signal that was rejected/inactive is NOT silently retried");
    }
}

static void failures() {
    SECTION("Timeouts and errors: query the status before anything else");
    {
        World w("timeout_exists");
        w.gw.placeThrows = true;
        w.gw.orderExistsAfterThrow = true;
        RunReport r = w.run(true);
        EXPECT(w.gw.placed.size() == 1, "the failed call is NOT retried (one attempt only)");
        EXPECT(r.outcome == Outcome::Sent && w.logHas("Tiger has the order"), "order found at Tiger by its tag -> reported as sent");
    }
    {
        World w("timeout_missing");
        w.gw.placeThrows = true;
        RunReport r = w.run(true);
        EXPECT(r.outcome == Outcome::Uncertain && r.exitCode() == 3, "call failed and no order found -> UNCERTAIN, exit code 3");
        EXPECT(w.gw.placed.size() == 1, "still only one attempt");
        w.gw.placeThrows = false;
        RunReport r2 = w.run(true);
        EXPECT(r2.outcome == Outcome::AlreadyHandled && w.gw.placed.size() == 1, "running again does not resend (the journal blocks it)");
    }
    {
        World w("unreadable_orders");
        w.gw.ordersThrow = true;
        RunReport r = w.run(true);
        EXPECT(r.outcome == Outcome::Refused && w.gw.placed.empty(), "cannot read orders from Tiger -> refuse");
    }
    {
        World w("unreadable_position");
        w.gw.positionThrows = true;
        RunReport r = w.run(true);
        EXPECT(r.outcome == Outcome::Refused && w.gw.placed.empty(), "cannot read the position from Tiger -> refuse");
    }
    {
        World w("unreadable_bars");
        w.gw.barsThrow = true;
        RunReport r = w.run(true);
        EXPECT(r.outcome == Outcome::Refused && w.gw.placed.empty(), "cannot read bars -> refuse");
    }
    {
        World w("journal_unwritable");
        w.cfg.journalPath = (w.dir / "no_such_dir" / "x" / "j.csv").string();
        fs::create_directories(w.dir / "no_such_dir");
        std::ofstream(w.dir / "no_such_dir" / "x") << "i am a file, so a folder cannot be created here";
        RunReport r = w.run(true);
        EXPECT(r.outcome == Outcome::Refused && w.gw.placed.empty(), "journal cannot be written -> no order is sent");
    }
}

static void paperAndKillSwitch() {
    SECTION("Paper-only and the kill switch");
    {
        World w("notpaper");
        w.gw.paper = PaperCheck{false, "accountType = STANDARD"};
        RunReport r = w.run(true);
        EXPECT(r.outcome == Outcome::Refused && w.gw.placed.empty(), "account not confirmed as PAPER -> refuse, nothing sent");
        EXPECT(w.logHas("PAPER"), "the refusal says why");
    }
    {
        World w("paperthrows");
        w.gw.paperThrows = true;
        RunReport r = w.run(true);
        EXPECT(r.outcome == Outcome::Refused && w.gw.placed.empty(), "cannot reach the API to check the account -> refuse");
    }
    {
        World w("kill");
        std::ofstream(w.cfg.killSwitchPath) << "stop";
        RunReport r = w.run(true);
        EXPECT(r.outcome == Outcome::Refused && w.gw.placed.empty() && w.logHas("kill-switch"), "kill-switch file -> refuse, nothing sent");
        EXPECT(w.gw.paperChecks == 0, "the kill switch is checked before anything else");
        fs::remove(w.cfg.killSwitchPath);
        EXPECT(w.run(true).outcome == Outcome::Sent, "after deleting the file, orders are allowed again");
    }
}

static void limitsAndPending() {
    SECTION("Limits and pending orders");
    {
        World w("pending");
        w.gw.orders.push_back(order("D05", "BUY", "Submitted", "other", kToday.plusDays(-1)));
        RunReport r = w.run(true);
        EXPECT(r.outcome == Outcome::Pending && w.gw.placed.empty(), "an earlier order still open (symbol shown as D05) -> wait, nothing sent");
    }
    {
        World w("partialfill");
        w.gw.orders.push_back(order("D05.SI", "BUY", "PartiallyFilled", "", kToday.plusDays(-1)));
        RunReport r = w.run(true);
        EXPECT(r.outcome == Outcome::Pending && w.gw.placed.empty(), "a partly filled order that is still open -> wait");
    }
    {
        World w("finished");
        w.gw.orders.push_back(order("D05", "SELL", "Filled", "TS:D05.SI:20261201:S", kToday.plusDays(-29)));
        RunReport r = w.run(true);
        EXPECT(r.outcome == Outcome::Sent, "an old FINISHED order does not block a new signal");
    }
    {
        World w("otherstock");
        w.gw.orders.push_back(order("O39", "BUY", "Submitted", "other", kToday));
        RunReport r = w.run(true);
        EXPECT(r.outcome == Outcome::Sent, "an open order in a DIFFERENT stock does not block this one");
    }
    {
        World w("perday");
        w.gw.orders.push_back(order("O39", "BUY", "Filled", "TS:O39.SI:20261230:B", kToday));
        RunReport r = w.run(true);
        EXPECT(r.outcome == Outcome::Refused && w.gw.placed.empty(), "1 order already sent today -> second is refused (limit 1)");
        w.cfg.maxOrdersPerDay = 2;
        EXPECT(w.run(true).outcome == Outcome::Sent, "with the limit raised to 2 it goes through");
    }
    {
        World w("maxshares");
        w.cfg.maxShares = 5;
        RunReport r = w.run(true);
        EXPECT(r.outcome == Outcome::Refused && w.gw.placed.empty(), "order size 10 above max_shares 5 -> refuse");
    }
}

static void dataChecks() {
    SECTION("Stale data, unfinished session, holidays, short history");
    {
        World w("stale");
        w.gw.bars = makeBars(kBuyCloses, kToday.plusDays(-10));
        RunReport r = w.run(true);
        EXPECT(r.outcome == Outcome::Refused && w.gw.placed.empty() && w.logHas("stale"), "newest bar 10 days old -> refuse (stale)");
    }
    {
        World w("early");
        RunReport r = w.run(true, Now{kToday, 16 * 60});
        EXPECT(r.outcome == Outcome::Refused && w.gw.placed.empty(), "today's bar read at 16:00 (market open) -> refuse");
        EXPECT(w.run(true, Now{kToday, 17 * 60 + 30}).outcome == Outcome::Sent, "at 17:30 or later it is allowed");
    }
    {
        World w("holiday");
        w.gw.bars = makeBars(kBuyCloses, kToday.plusDays(-1));   // no bar for today
        RunReport r = w.run(true);
        EXPECT(r.outcome == Outcome::Sent && w.gw.placed[0].mark == "TS:D05.SI:20261229:B",
               "no bar today (holiday): signal is for the last real bar and tagged with ITS date");
        EXPECT(w.run(true).outcome == Outcome::AlreadyHandled, "running again the next evening on the same bar -> not sent twice");
    }
    {
        World w("future");
        w.gw.bars = makeBars(kBuyCloses, kToday.plusDays(1));
        EXPECT(w.run(true).outcome == Outcome::Refused, "a bar dated in the future -> refuse");
    }
    {
        World w("short");
        w.gw.bars = makeBars({10, 10, 11}, kToday);
        RunReport r = w.run(true);
        EXPECT(r.outcome == Outcome::NoSignal && w.gw.placed.empty(), "fewer bars than the window -> no signal");
    }
    {
        World w("empty");
        w.gw.bars.clear();
        EXPECT(w.run(true).outcome == Outcome::Refused, "no bars at all -> refuse");
    }
    {
        World w("badprice");
        w.gw.bars[2].close = 0;
        EXPECT(w.run(true).outcome == Outcome::Refused, "a zero close in the data -> refuse");
    }
}

// The paper trader must reach the same decision as the backtester, because both use Strategy.
static void sameAsBacktester() {
    SECTION("Same decisions as the backtester (same Strategy class)");
    // Flat for 15 days, then rising, then falling: 80 days.
    std::vector<double> closes;
    for (int i = 0; i < 80; ++i) closes.push_back(i < 15 ? 10.0 : (i < 45 ? 10.0 + 0.1 * (i - 15) : 13.0 - 0.15 * (i - 45)));
    std::vector<Bar> bars = makeBars(closes, Date{2019, 6, 30});

    BacktestConfig bc;
    bc.strategy.window = 5;
    bc.strategy.buffer = 0.01;
    bc.strategy.size = 10;
    bc.initialCash = 100000;
    bc.tradeStart = bars.front().date;
    bc.tradeEnd = bars.back().date;
    BacktestResult br = runBacktest(bars, {}, bc);

    // Before the first fill the backtester is flat, so its signals can be compared with a flat paper account.
    int checked = 0, mismatches = 0, firstBuy = -1;
    for (size_t i = 0; i < br.signals.size(); ++i) {
        if (br.signals[i].action == Action::Buy) { firstBuy = static_cast<int>(i); break; }
    }
    EXPECT(firstBuy > 0, "the test series produces a first buy signal (sanity check)");
    for (int i = 0; i <= firstBuy; ++i) {
        World w("bt" + std::to_string(i));
        // Feed the paper trader the bars up to that day, ending on that day.
        size_t idx = 0;
        while (idx < bars.size() && bars[idx].date < br.signals[i].date) ++idx;
        w.gw.bars.assign(bars.begin(), bars.begin() + idx + 1);
        w.gw.pos = 0;
        Now now{bars[idx].date, 18 * 60};
        w.gw.today = now.today;
        RunReport r = w.run(false, now);
        bool paperBuy = (r.outcome == Outcome::DryRun);
        bool btBuy = (br.signals[i].action == Action::Buy);
        ++checked;
        if (paperBuy != btBuy) ++mismatches;
    }
    EXPECT(checked > 5 && mismatches == 0, "paper trader and backtester agree on every day up to and including the first buy");

    // And one SELL check with holding: the backtester sells at the first Sell signal after its buy.
    int firstSell = -1;
    for (size_t i = static_cast<size_t>(firstBuy) + 1; i < br.signals.size(); ++i)
        if (br.signals[i].action == Action::Sell) { firstSell = static_cast<int>(i); break; }
    EXPECT(firstSell > firstBuy, "the series also produces a sell after the buy (sanity check)");
    if (firstSell > 0) {
        World w("btsell");
        size_t idx = 0;
        while (idx < bars.size() && bars[idx].date < br.signals[firstSell].date) ++idx;
        w.gw.bars.assign(bars.begin(), bars.begin() + idx + 1);
        w.gw.pos = 10;
        Now now{bars[idx].date, 18 * 60};
        w.gw.today = now.today;
        RunReport r = w.run(true, now);
        EXPECT(r.outcome == Outcome::Sent && w.gw.placed[0].side == Side::Sell, "holding 10 on the backtester's sell day -> the paper trader sells too");
    }
}

static void configFile() {
    SECTION("Trader config file");
    fs::path dir = fs::temp_directory_path() / "tradingstrats_trader_conf";
    fs::remove_all(dir);
    fs::create_directories(dir);
    auto write = [&](const char* name, const std::string& text) {
        std::ofstream(dir / name) << text;
        return (dir / name).string();
    };
    auto fails = [&](const std::string& path, const std::string& needle) {
        try { loadTraderConfig(path); } catch (const std::exception& e) { return std::string(e.what()).find(needle) != std::string::npos; }
        return false;
    };
    TraderConfig c = loadTraderConfig(write("ok.conf", "# comment\ndata_symbol=D05.SI\ntrade_symbol=D05\nwindow=200\nbuffer=0.01\nsize=10\nmax_shares=10\n"));
    EXPECT(c.dataSymbol == "D05.SI" && c.tradeSymbol == "D05" && c.strategy.window == 200 && c.maxShares == 10, "a valid file loads");
    EXPECT(fails(write("typo.conf", "data_symbol=A\ntrade_symbol=A\nmax_shaers=10\n"), "max_shaers"), "an unknown key (typo) is an error naming the key");
    EXPECT(fails(write("lmt.conf", "data_symbol=A\ntrade_symbol=A\norder_type=LMT\n"), "MKT"), "order_type other than MKT is refused");
    EXPECT(fails(write("num.conf", "data_symbol=A\ntrade_symbol=A\nsize=ten\n"), "size"), "a non-number is an error naming the key");
    EXPECT(fails(write("miss.conf", "window=5\n"), "required"), "missing symbols -> error");
    EXPECT(fails(write("zero.conf", "data_symbol=A\ntrade_symbol=A\nmax_shares=0\n"), "at least 1"), "max_shares=0 -> error");
    EXPECT(fails((dir / "none.conf").string(), "cannot open"), "missing file -> error");
    std::string repoConf = std::string(PROJECT_DIR) + "/paper_trader.conf";
    bool loads = true;
    try { loadTraderConfig(repoConf); } catch (...) { loads = false; }
    EXPECT(loads, "the paper_trader.conf shipped in the repo loads");
    fs::remove_all(dir);
}

static std::string slurp(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

static void structure() {
    SECTION("Order code lives in one file only (source scan)");
    fs::path src = fs::path(PROJECT_DIR) / "src";
    int filesWithPlaceOrder = 0;
    bool anyOther = false;
    for (const auto& e : fs::recursive_directory_iterator(src)) {
        if (!e.is_regular_file()) continue;
        std::string name = e.path().filename().string();
        std::string text = slurp(e.path());
        if (text.find("place_order(") != std::string::npos) {
            ++filesWithPlaceOrder;
            EXPECT(name == "tiger_orders.cpp", ("place_order( is only in tiger_orders.cpp (found in " + name + ")").c_str());
        }
        for (const char* word : {"cancel_order", "modify_order", "transfer_position", "place_forex_order", "place_option_order"})
            if (text.find(word) != std::string::npos) anyOther = true;
    }
    EXPECT(filesWithPlaceOrder == 1, "exactly one file sends orders");
    EXPECT(!anyOther, "no cancel / modify / transfer functions anywhere in src/");

    std::string orders = slurp(src / "tiger" / "tiger_orders.cpp");
    size_t checkAt = orders.find("paper.confirmed");
    size_t sendAt = orders.find("place_order(");
    EXPECT(checkAt != std::string::npos && sendAt != std::string::npos && checkAt < sendAt,
           "tiger_orders.cpp checks paper.confirmed BEFORE it calls place_order");
    EXPECT(orders.find("account()") != std::string::npos, "the check asks the API again (account()), it is not cached");

    std::string mainText = slurp(src / "paper_trader_main.cpp");
    EXPECT(mainText.find("--live") == std::string::npos && mainText.find("\"live\"") == std::string::npos, "no live-trading option in the CLI");
    EXPECT(mainText.find("--send") != std::string::npos, "orders need --send");
}

int main() {
    std::cout << std::unitbuf;   // show every line immediately, even if a test crashes
    try {
    basics();
    signalsAndDryRun();
    neverTwice();
    failures();
    paperAndKillSwitch();
    limitsAndPending();
    dataChecks();
    sameAsBacktester();
    configFile();
    structure();
    } catch (const std::exception& e) {
        std::cout << "  FAIL  a test threw an exception: " << e.what() << std::endl;
        ++testutil::failures();
    }
    return testutil::finish();
}
