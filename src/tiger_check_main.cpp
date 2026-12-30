// tiger_check: READ-ONLY look at your Tiger account and (optionally) daily bars.
//
//   tiger_check --config <tiger_openapi_config.properties>
//   tiger_check --config <file> --symbol D05 --from 2020-12-28 --to 2021-01-05 [--raw] [--compare data/O39_bars.csv]
//
// It never places, changes or cancels an order and never prints the private key.
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <string>

#include "data_loader.h"
#include "tiger/bar_compare.h"
#include "tiger/tiger_reader.h"

static void usage() {
    std::cerr << "usage: tiger_check --config <properties file> [--symbol S --from YYYY-MM-DD --to YYYY-MM-DD]\n"
                 "                   [--raw] [--compare <bars.csv>] [--grab-permission]\n"
                 "  --config  path to tiger_openapi_config.properties (or set env TIGER_PROPS_PATH).\n"
                 "            It must be OUTSIDE any git repository.\n"
                 "  --raw     ask for unadjusted prices (default is Tiger's forward-adjusted ones)\n"
                 "  --compare compare the fetched bars with one of our CSV files\n"
                 "  --probe   diagnose missing bars: permissions, SGX symbol names, and a US control stock\n"
                 "  --grab-permission  take the quote permission from other logins (only if quotes are refused)\n";
}

static void printBars(const std::vector<Bar>& bars) {
    std::printf("  %-10s %10s %10s %10s %10s\n", "date", "open", "high", "low", "close");
    for (const auto& b : bars)
        std::printf("  %-10s %10.4f %10.4f %10.4f %10.4f\n", b.date.toString().c_str(), b.open, b.high, b.low, b.close);
}

// Each step is separate: one failing step must not hide the others.
static void runProbe(TigerReader& tiger) {
    std::printf("\nPROBE 1: market-data permissions\n");
    try {
        std::printf("  %s\n", tiger.quotePermissions().c_str());
    } catch (const TigerError& e) { std::printf("  failed: %s\n", e.what()); }

    std::printf("\nPROBE 2: Tiger's symbol list, searching for the SGX codes D05 / O39 / U11 / ES3\n");
    for (const char* market : {"SG", "ALL"}) {
        for (const char* needle : {"D05", "O39", "U11", "ES3"}) {
            try {
                size_t total = 0;
                auto hits = tiger.searchSymbols(market, needle, total);
                std::printf("  market %-3s: list has %zu entries; '%s' matches %zu\n", market, total, needle, hits.size());
                for (size_t i = 0; i < hits.size() && i < 5; ++i) std::printf("      %s\n", hits[i].c_str());
            } catch (const TigerError& e) { std::printf("  market %s: failed: %s\n", market, e.what()); break; }
        }
    }

    std::printf("\nPROBE 3: control: daily bars for a US stock (AAPL) over the same dates\n");
    try {
        auto bars = tiger.dailyBars("AAPL", Date{2020, 12, 28}, Date{2021, 1, 5}, BarRight::Raw);
        std::printf("  AAPL: %zu bars returned%s\n", bars.size(),
                    bars.empty() ? "  -> history is NOT working for this account even for US stocks" : "");
        printBars(bars);
    } catch (const TigerError& e) { std::printf("  failed: %s\n", e.what()); }
}

int main(int argc, char** argv) {
    std::string config, symbol, fromText, toText, compareCsv;
    bool raw = false, grab = false, probe = false;
    std::string contractSymbol;
    if (const char* env = std::getenv("TIGER_PROPS_PATH")) config = env;

    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto next = [&](std::string& dst) {
            if (i + 1 >= argc) { usage(); std::exit(2); }
            dst = argv[++i];
        };
        if (a == "--config") next(config);
        else if (a == "--symbol") next(symbol);
        else if (a == "--from") next(fromText);
        else if (a == "--to") next(toText);
        else if (a == "--compare") next(compareCsv);
        else if (a == "--raw") raw = true;
        else if (a == "--grab-permission") grab = true;
        else if (a == "--probe") probe = true;
        else if (a == "--contract") next(contractSymbol);
        else { usage(); return 2; }
    }
    if (config.empty()) { usage(); return 2; }

    Date from, to;
    bool wantBars = !symbol.empty();
    if (wantBars && (!Date::parse(fromText, from) || !Date::parse(toText, to))) {
        std::cerr << "error: --symbol needs --from and --to as YYYY-MM-DD\n";
        return 2;
    }

    try {
        TigerReader tiger(config, grab);

        TigerAccount acct = tiger.account();
        std::printf("ACCOUNT\n");
        std::printf("  number            : %s\n", acct.maskedAccount.c_str());
        std::printf("  API accountType   : %s\n", acct.apiAccountType.empty() ? "(not returned)" : acct.apiAccountType.c_str());
        std::printf("  paper confirmed   : %s\n", acct.paper.confirmed ? "YES" : "NO");
        std::printf("  why               : %s\n", acct.paper.reason.c_str());
        std::printf("  (number has 17+ digits like a paper account: %s. This is only a hint, not proof.)\n",
                    acct.numberLooksPaper ? "yes" : "no");

        std::printf("\nCASH\n");
        auto cash = tiger.cash();
        if (cash.empty()) std::printf("  (none returned)\n");
        for (const auto& c : cash)
            std::printf("  %-4s %-12s cash %14.2f  buying power %14.2f  positions %14.2f\n", c.currency.c_str(),
                        c.category.c_str(), c.cashBalance, c.buyingPower, c.grossPositionValue);

        std::printf("\nPOSITIONS\n");
        auto pos = tiger.positions();
        if (pos.empty()) std::printf("  (flat: no positions)\n");
        for (const auto& p : pos)
            std::printf("  %-8s %-3s %-4s qty %8lld  avg cost %10.4f  last %10.4f  value %12.2f  unrealised %10.2f\n",
                        p.symbol.c_str(), p.market.c_str(), p.currency.c_str(), p.quantity, p.averageCost,
                        p.latestPrice, p.marketValue, p.unrealizedPnl);

        if (probe) runProbe(tiger);
        if (!contractSymbol.empty()) {
            std::printf("\nCONTRACT %s\n", contractSymbol.c_str());
            std::printf("  %s\n", tiger.contractInfo(contractSymbol).c_str());
        }

        if (wantBars) {
            std::printf("\nDAILY BARS %s %s..%s (%s)\n", symbol.c_str(), fromText.c_str(), toText.c_str(),
                        raw ? "raw, unadjusted" : "Tiger forward-adjusted");
            auto bars = tiger.dailyBars(symbol, from, to, raw ? BarRight::Raw : BarRight::Adjusted);
            if (bars.empty()) {
                std::printf("  Tiger returned NO bars for this symbol and range. If this is an SGX symbol, Tiger may not\n"
                            "  provide SGX history to this account. Keep using the CSV files.\n");
            } else {
                printBars(bars);
            }

            if (!compareCsv.empty() && !bars.empty()) {
                auto csv = loadBars(compareCsv).bars;
                CompareResult r = compareBars(bars, csv);
                std::printf("\nCOMPARE with %s (Tiger / CSV)\n", compareCsv.c_str());
                std::printf("  %-10s %9s %9s %9s %9s | %9s %9s %9s %9s | %s\n", "date", "T.open", "T.high", "T.low",
                            "T.close", "C.open", "C.high", "C.low", "C.close", "close ratio");
                for (const auto& d : r.matched)
                    std::printf("  %-10s %9.4f %9.4f %9.4f %9.4f | %9.4f %9.4f %9.4f %9.4f | %.6f\n",
                                d.date.toString().c_str(), d.a.open, d.a.high, d.a.low, d.a.close, d.b.open,
                                d.b.high, d.b.low, d.b.close, d.closeRatio);
                for (const auto& d : r.onlyInA) std::printf("  only in Tiger: %s\n", d.toString().c_str());
                // CSV dates outside the fetched range are expected, so only list those inside it.
                for (const auto& d : r.onlyInB)
                    if (d >= from && d <= to) std::printf("  only in CSV  : %s\n", d.toString().c_str());
                if (!r.matched.empty()) {
                    std::printf("  matched %zu dates; close ratio from %.6f to %.6f\n", r.matched.size(), r.minRatio,
                                r.maxRatio);
                    std::printf(r.maxRatio - r.minRatio < 1e-4 * r.maxRatio
                                    ? "  -> one constant factor: the two sources differ only by a price adjustment.\n"
                                    : "  -> the ratio is NOT constant: the sources disagree on more than an adjustment factor.\n");
                }
            }
        }
        return 0;
    } catch (const DataError& e) {
        std::cerr << "data error: " << e.what() << "\n";
        return 1;
    } catch (const TigerError& e) {
        std::cerr << "tiger error: " << e.what() << "\n";
        return 1;
    } catch (const std::exception& e) {
        std::cerr << "error: " << e.what() << "\n";
        return 1;
    }
}
