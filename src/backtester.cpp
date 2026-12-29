#include "backtester.h"
#include <chrono>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>

void enforceTestLock(const std::vector<Bar>& bars, const BacktestConfig& cfg) {
    if (cfg.unlockTest) return;
    if (cfg.tradeEnd >= testSetStart())
        throw TestLockError("trade window ends " + cfg.tradeEnd.toString() +
                            ", which reaches the locked test set (2022+). Pass --unlock-test to override.");
    for (const Bar& b : bars)
        if (b.date >= testSetStart())
            throw TestLockError("data contains " + b.date.toString() +
                                ", which is in the locked test set (2022+). "
                                "Remove those rows or pass --unlock-test.");
}

void logUnlockUse(const std::string& logPath, const std::string& commandLine) {
    const std::filesystem::path parent = std::filesystem::path(logPath).parent_path();
    if (!parent.empty()) std::filesystem::create_directories(parent);  // e.g. logs/
    std::ofstream out(logPath, std::ios::app);
    if (!out) throw std::runtime_error("cannot write unlock log: " + logPath);
    std::time_t now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::tm utc{};
#ifdef _WIN32
    gmtime_s(&utc, &now);
#else
    gmtime_r(&now, &utc);
#endif
    out << std::put_time(&utc, "%Y-%m-%dT%H:%M:%SZ") << "  --unlock-test used: " << commandLine << "\n";
}

TradeStats summarizeTrades(const std::vector<Trade>& trades) {
    TradeStats s;
    double winSum = 0, lossSum = 0;
    int losses = 0;
    for (const Trade& t : trades) {
        if (t.open) continue;  // an unfinished trade is not a win or a loss yet
        ++s.count;
        if (t.netPnl > 0) { ++s.wins; winSum += t.netPnl; }
        else { ++losses; lossSum += t.netPnl; }
    }
    if (s.count > 0) s.winRate = static_cast<double>(s.wins) / s.count;
    if (s.wins > 0) s.avgWin = winSum / s.wins;
    if (losses > 0) s.avgLoss = lossSum / losses;
    return s;
}

BacktestResult runBacktest(const std::vector<Bar>& bars, const std::vector<Dividend>& dividends,
                           const BacktestConfig& cfg) {
    enforceTestLock(bars, cfg);

    BacktestResult result;
    Strategy strategy(cfg.strategy);
    SimBroker broker(cfg.initialCash, cfg.costs, cfg.slippage);
    SimBroker buyHold(cfg.initialCash, cfg.costs, cfg.slippage);  // benchmark: buy once, hold
    const bool byValue = cfg.tradeValue > 0;

    int warmupBars = 0;
    for (const Bar& b : bars)
        if (b.date < cfg.tradeStart) ++warmupBars;
    if (warmupBars < cfg.strategy.window)
        result.warnings.push_back("only " + std::to_string(warmupBars) + " warm-up bars before " +
                                  cfg.tradeStart.toString() + " (window is " +
                                  std::to_string(cfg.strategy.window) + ")");

    Trade current;           // the trade being held, if any
    bool inTrade = false;
    size_t nextDiv = 0;      // dividends are sorted, so a moving index is enough
    bool buyHoldStarted = false;
    double peak = cfg.initialCash, bhPeak = cfg.initialCash;
    double lastClose = 0;

    for (const Bar& bar : bars) {  // one day at a time; we only ever look at `bar`
        if (bar.date > cfg.tradeEnd) break;
        const bool inWindow = bar.date >= cfg.tradeStart;

        // 1) Dividends go to whoever held shares BEFORE today's order fills. So a
        //    buy filled today earns nothing today; a sell filled today still does.
        while (nextDiv < dividends.size() && dividends[nextDiv].date <= bar.date) {
            if (inWindow) {
                const double amount = broker.creditDividend(dividends[nextDiv].amount);
                if (inTrade) current.dividends += amount;
                result.dividends += amount;
                result.buyHold.dividends += buyHold.creditDividend(dividends[nextDiv].amount);
            }
            ++nextDiv;
        }

        // 2) Fill yesterday's signal at today's open.
        if (inWindow) {
            if (auto fill = broker.executeAtOpen(bar)) {
                if (fill->side == Side::Buy) {
                    current = Trade{};
                    current.entryDate = fill->date;
                    current.shares = fill->shares;
                    current.entryPrice = fill->price;
                    current.entryCost = fill->cost;
                    inTrade = true;
                    const double invested = fill->shares * fill->price + fill->cost;
                    if (invested > result.maxInvested) result.maxInvested = invested;
                } else {
                    current.exitDate = fill->date;
                    current.exitPrice = fill->price;
                    current.exitCost = fill->cost;
                    current.netPnl = (current.exitPrice - current.entryPrice) * current.shares -
                                     current.entryCost - current.exitCost + current.dividends;
                    result.trades.push_back(current);
                    inTrade = false;
                }
            }
            // Buy-and-hold: buy on the first trading day's open, then never sell.
            if (!buyHoldStarted) {
                if (byValue) buyHold.placeBuyNotional(cfg.tradeValue);
                else buyHold.placeOrder(Side::Buy, cfg.strategy.size);
                if (auto f = buyHold.executeAtOpen(bar)) {
                    result.buyHold.bought = true;
                    result.buyHold.entryDate = f->date;
                    result.buyHold.entryPrice = f->price;
                    result.buyHold.shares = f->shares;
                    result.buyHold.entryCost = f->cost;
                    result.buyHold.maxInvested = f->shares * f->price + f->cost;
                }
                buyHoldStarted = true;
            }
        }

        // 3) Today's close is now known: ask the strategy. Warm-up days feed the
        //    average but never place orders.
        const Action action = strategy.onClose(bar.close, broker.position() > 0);
        lastClose = bar.close;
        if (inWindow) {
            result.signals.push_back({bar.date, action});
            if (action == Action::Buy) {
                if (byValue) broker.placeBuyNotional(cfg.tradeValue);
                else broker.placeOrder(Side::Buy, cfg.strategy.size);
            }
            if (action == Action::Sell) broker.placeOrder(Side::Sell, broker.position());

            // 4) Mark equity at today's close and track the worst fall from a peak,
            //    for the strategy and for buy-and-hold alike.
            const double eq = broker.equity(bar.close);
            result.equity.push_back({bar.date, eq});
            if (eq > peak) peak = eq;
            if (peak - eq > result.maxDrawdown) result.maxDrawdown = peak - eq;

            const double bhEq = buyHold.equity(bar.close);
            if (bhEq > bhPeak) bhPeak = bhEq;
            if (bhPeak - bhEq > result.buyHold.maxDrawdown) result.buyHold.maxDrawdown = bhPeak - bhEq;
        }
    }
    // An order placed on the very last day is simply never filled: there is no next open.

    // Still holding at the end: value it at the last close LESS the estimated cost of selling.
    if (inTrade) {
        current.open = true;
        current.exitDate = result.equity.empty() ? current.entryDate : result.equity.back().date;
        current.exitPrice = lastClose;
        current.exitCost = broker.estimatedExitCost(lastClose);  // slippage + fees
        current.netPnl = (current.exitPrice - current.entryPrice) * current.shares -
                         current.entryCost - current.exitCost + current.dividends;
        result.trades.push_back(current);
        result.estExitCost = current.exitCost;
    }

    // P&L split, built from the trades...
    for (const Trade& t : result.trades) {
        if (t.open) result.unrealisedPnl += t.netPnl - t.dividends;
        else result.realisedPnl += t.netPnl - t.dividends;
    }
    // ...and the total, built independently from the cash account.
    result.finalEquity = broker.cash() + broker.liquidationValue(lastClose);
    result.netProfit = result.finalEquity - cfg.initialCash;

    for (const Fill& f : broker.fills()) result.feesPaid += f.cost;
    result.stats = summarizeTrades(result.trades);
    result.skippedOrders = static_cast<int>(broker.rejections().size());
    for (const auto& r : broker.rejections()) result.warnings.push_back(r);
    if (result.maxInvested > 0) result.drawdownPctInvested = result.maxDrawdown / result.maxInvested;
    if (cfg.initialCash > 0) result.drawdownPctStartCash = result.maxDrawdown / cfg.initialCash;

    BuyHoldResult& bh = result.buyHold;
    bh.estExitCost = buyHold.estimatedExitCost(lastClose);
    bh.profit = buyHold.cash() + buyHold.liquidationValue(lastClose) - cfg.initialCash;
    if (bh.maxInvested > 0) bh.drawdownPctInvested = bh.maxDrawdown / bh.maxInvested;
    return result;
}

void writeTradesCsv(const std::string& path, const std::vector<Trade>& trades) {
    std::ofstream out(path);
    if (!out) throw std::runtime_error("cannot write trades file: " + path);
    out << std::fixed << std::setprecision(4);
    out << "entry_date,exit_date,shares,entry_price,exit_price,entry_cost,exit_cost,"
           "dividends,net_pnl,status\n";
    for (const Trade& t : trades)
        out << t.entryDate.toString() << ',' << t.exitDate.toString() << ',' << t.shares << ','
            << t.entryPrice << ',' << t.exitPrice << ',' << t.entryCost << ',' << t.exitCost << ','
            << t.dividends << ',' << t.netPnl << ',' << (t.open ? "open" : "closed") << "\n";
}

static std::string csvSafe(std::string s) {
    for (char& c : s)
        if (c == ',' || c == '\n' || c == '\r') c = ';';
    return s;
}

void appendRunLog(const std::string& logPath, const std::string& label, const std::string& barsFile,
                  const std::string& dividendsFile, const BacktestConfig& cfg, const BacktestResult& r) {
    const std::filesystem::path parent = std::filesystem::path(logPath).parent_path();
    if (!parent.empty()) std::filesystem::create_directories(parent);
    const bool fresh = !std::filesystem::exists(logPath) || std::filesystem::file_size(logPath) == 0;
    std::ofstream out(logPath, std::ios::app);
    if (!out) throw std::runtime_error("cannot write run log: " + logPath);

    if (fresh)
        out << "timestamp_utc,label,bars_file,dividends_file,buffer,window,sizing,slippage,gst,start_cash,"
               "trade_start,trade_end,unlock_test,net_profit,realised,unrealised,dividends,fees_paid,"
               "est_exit_cost,closed_trades,skipped_orders,max_drawdown,dd_pct_invested,max_invested,"
               "bh_profit,bh_max_drawdown,bh_dd_pct_invested\n";

    std::time_t now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::tm utc{};
#ifdef _WIN32
    gmtime_s(&utc, &now);
#else
    gmtime_r(&now, &utc);
#endif
    std::ostringstream sizing;
    if (cfg.tradeValue > 0) sizing << "S$" << cfg.tradeValue << " per trade (fractional)";
    else sizing << cfg.strategy.size << " shares";

    out << std::put_time(&utc, "%Y-%m-%dT%H:%M:%SZ") << ',' << csvSafe(label) << ',' << csvSafe(barsFile)
        << ',' << csvSafe(dividendsFile) << ',' << cfg.strategy.buffer << ',' << cfg.strategy.window << ','
        << csvSafe(sizing.str()) << ',' << cfg.slippage << ',' << cfg.costs.gstRate << ',' << cfg.initialCash
        << ',' << cfg.tradeStart.toString() << ',' << cfg.tradeEnd.toString() << ','
        << (cfg.unlockTest ? 1 : 0) << std::fixed << std::setprecision(4) << ',' << r.netProfit << ','
        << r.realisedPnl << ',' << r.unrealisedPnl << ',' << r.dividends << ',' << r.feesPaid << ','
        << r.estExitCost << ',' << r.stats.count << ',' << r.skippedOrders << ',' << r.maxDrawdown << ','
        << r.drawdownPctInvested << ',' << r.maxInvested << ',' << r.buyHold.profit << ','
        << r.buyHold.maxDrawdown << ',' << r.buyHold.drawdownPctInvested << "\n";
}
