// Command-line backtester.
//   backtest [--bars F] [--dividends F] [--trades-out F] [--window N] [--buffer X]
//            [--size N | --trade-value S$] [--slippage X] [--gst X] [--cash X]
//            [--trade-start YYYY-MM-DD] [--trade-end YYYY-MM-DD] [--unlock-test]
//            [--label TEXT] [--run-log F]
// Every run appends one row to the run log (default logs/runs.csv).
// Exit codes: 0 ok, 1 data/lock/run error, 2 bad usage.
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include "backtester.h"
#include "data_loader.h"

namespace {

[[noreturn]] void usage(const std::string& why) {
    std::cerr << "error: " << why << "\n"
              << "usage: backtest [--bars F] [--dividends F] [--trades-out F] [--window N]\n"
                 "                [--buffer X] [--size N | --trade-value S$] [--slippage X] [--gst X]\n"
                 "                [--cash X] [--trade-start D] [--trade-end D] [--unlock-test]\n"
                 "                [--label TEXT] [--run-log F]\n";
    std::exit(2);
}

double toDouble(const std::string& flag, const std::string& v) {
    char* end = nullptr;
    double d = std::strtod(v.c_str(), &end);
    if (v.empty() || *end != '\0') usage("bad number for " + flag + ": '" + v + "'");
    return d;
}

Date toDate(const std::string& flag, const std::string& v) {
    Date d;
    if (!Date::parse(v, d)) usage("bad date for " + flag + ": '" + v + "' (want YYYY-MM-DD)");
    return d;
}

std::string money(double v) {
    std::ostringstream os;
    os << std::fixed << std::setprecision(2) << (v < 0 ? "-" : "") << "S$" << std::abs(v);
    return os.str();
}

std::string pct(double fraction) {
    std::ostringstream os;
    os << std::fixed << std::setprecision(1) << fraction * 100 << "%";
    return os.str();
}

}  // namespace

int main(int argc, char** argv) {
    std::string barsPath = "data/D05_bars.csv";
    std::string divsPath = "data/D05_dividends.csv";
    std::string tradesOut = "trades.csv";
    std::string unlockLog = "logs/unlock_test.log";
    std::string runLog = "logs/runs.csv";
    std::string label;
    BacktestConfig cfg;
    bool tradeEndGiven = false;

    std::string commandLine;
    for (int i = 0; i < argc; ++i) commandLine += std::string(i ? " " : "") + argv[i];

    for (int i = 1; i < argc; ++i) {
        const std::string flag = argv[i];
        if (flag == "--unlock-test") { cfg.unlockTest = true; continue; }
        if (i + 1 >= argc) usage("missing value after " + flag);
        const std::string v = argv[++i];
        if (flag == "--bars") barsPath = v;
        else if (flag == "--dividends") divsPath = v;
        else if (flag == "--trades-out") tradesOut = v;
        else if (flag == "--run-log") runLog = v;
        else if (flag == "--label") label = v;
        else if (flag == "--window") cfg.strategy.window = static_cast<int>(toDouble(flag, v));
        else if (flag == "--buffer") cfg.strategy.buffer = toDouble(flag, v);
        else if (flag == "--size") cfg.strategy.size = static_cast<int>(toDouble(flag, v));
        else if (flag == "--trade-value") cfg.tradeValue = toDouble(flag, v);
        else if (flag == "--slippage") cfg.slippage = toDouble(flag, v);
        else if (flag == "--gst") cfg.costs.gstRate = toDouble(flag, v);
        else if (flag == "--cash") cfg.initialCash = toDouble(flag, v);
        else if (flag == "--trade-start") cfg.tradeStart = toDate(flag, v);
        else if (flag == "--trade-end") { cfg.tradeEnd = toDate(flag, v); tradeEndGiven = true; }
        else usage("unknown option " + flag);
    }

    // Log the unlock BEFORE doing anything else, so even a run that fails is recorded.
    if (cfg.unlockTest) {
        try {
            logUnlockUse(unlockLog, commandLine);
            std::cout << "WARNING: --unlock-test used (logged to " << unlockLog << ")\n";
        } catch (const std::exception& e) {
            std::cerr << "ERROR " << e.what() << "\n";
            return 1;
        }
    }

    try {
        BarsResult data = loadBars(barsPath);
        std::vector<Dividend> divs = loadDividends(divsPath);
        if (data.bars.empty()) throw DataError("no bars in " + barsPath);
        // With the lock opened, default the window end to the end of the data.
        if (cfg.unlockTest && !tradeEndGiven) cfg.tradeEnd = data.bars.back().date;

        std::cout << "bars file:      " << barsPath << "  (" << data.bars.size() << " rows, "
                  << data.bars.front().date.toString() << " to " << data.bars.back().date.toString() << ")\n"
                  << "dividends file: " << divsPath << "  (" << divs.size() << " rows)\n";
        for (const auto& w : data.warnings) std::cout << "data warning: " << w << "\n";

        std::cout << "trade window:   " << cfg.tradeStart.toString() << " to " << cfg.tradeEnd.toString()
                  << " (earlier bars only warm up the average)\n"
                  << "strategy:       window " << cfg.strategy.window << ", buffer "
                  << cfg.strategy.buffer * 100 << "%, ";
        if (cfg.tradeValue > 0)
            std::cout << "RESEARCH SIZING: " << money(cfg.tradeValue)
                      << " per trade, fractional shares, lot sizes ignored\n";
        else
            std::cout << "size " << cfg.strategy.size << " shares\n";
        std::cout << "costs:          slippage " << cfg.slippage * 100 << "%, GST " << cfg.costs.gstRate * 100
                  << "%, start cash " << money(cfg.initialCash) << "\n\n";

        BacktestResult r = runBacktest(data.bars, divs, cfg);
        writeTradesCsv(tradesOut, r.trades);
        appendRunLog(runLog, label, barsPath, divsPath, cfg, r);

        std::cout << std::fixed << std::setprecision(2);
        std::cout << "STRATEGY\n"
                  << "  net profit:       " << money(r.netProfit) << "  = realised " << money(r.realisedPnl)
                  << " + unrealised " << money(r.unrealisedPnl) << " + dividends " << money(r.dividends) << "\n"
                  << "  fees paid:        " << money(r.feesPaid) << "  (slippage is not in this; it is in the fill prices)\n"
                  << "  closed trades:    " << r.stats.count << "   win rate " << r.stats.winRate * 100
                  << "% (" << r.stats.wins << " wins)\n"
                  << "  average win/loss: " << money(r.stats.avgWin) << " / " << money(r.stats.avgLoss) << "\n"
                  << "  max drawdown:     " << money(r.maxDrawdown) << " = " << pct(r.drawdownPctInvested)
                  << " of the most invested (" << money(r.maxInvested) << "), "
                  << pct(r.drawdownPctStartCash) << " of starting cash\n";
        if (!r.trades.empty() && r.trades.back().open) {
            const Trade& o = r.trades.back();
            std::cout << "  OPEN POSITION:    " << std::setprecision(4) << o.shares << " shares, bought "
                      << o.entryDate.toString() << " at " << o.entryPrice << std::setprecision(2)
                      << "; valued at the last close " << std::setprecision(4) << o.exitPrice
                      << std::setprecision(2) << " minus estimated exit costs " << money(o.exitCost)
                      << " (slippage + fees) => unrealised " << money(r.unrealisedPnl) << "\n";
        } else {
            std::cout << "  open position:    none at the end\n";
        }

        const BuyHoldResult& bh = r.buyHold;
        std::cout << "BUY-AND-HOLD\n"
                  << "  net profit:       " << money(bh.profit) << "  (dividends " << money(bh.dividends)
                  << ", entry fees " << money(bh.entryCost) << ", estimated exit costs " << money(bh.estExitCost) << ")\n"
                  << "  entry:            " << std::setprecision(4) << bh.shares << " shares on "
                  << bh.entryDate.toString() << " at " << bh.entryPrice << std::setprecision(2) << "\n"
                  << "  max drawdown:     " << money(bh.maxDrawdown) << " = " << pct(bh.drawdownPctInvested)
                  << " of the amount invested (" << money(bh.maxInvested) << ")\n";

        std::cout << "skipped orders:     " << r.skippedOrders << "\n";
        for (const auto& w : r.warnings) std::cout << "warning: " << w << "\n";
        std::cout << "trades written to " << tradesOut << " (" << r.trades.size() << " rows); run logged to "
                  << runLog << "\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "ERROR " << e.what() << "\n";
        return 1;
    }
}
