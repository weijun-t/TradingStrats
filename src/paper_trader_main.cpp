// paper_trader: run ONCE each evening after the SGX close (after 17:30 Singapore time).
//
//   paper_trader --tiger-config <properties file> [--conf paper_trader.conf]            dry run (default)
//   paper_trader --tiger-config <properties file> [--conf paper_trader.conf] --send     really send the order
//   paper_trader --tiger-config <properties file> --status                               show position + recent orders
//
// PAPER ACCOUNTS ONLY: it refuses to do anything unless the Tiger API says the account is PAPER.
// There is no live-trading option. Exit codes: 0 ok, 1 refused/error, 2 bad usage, 3 uncertain.
#include <chrono>
#include <cstdio>
#include <ctime>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>

#include "tiger/tiger_orders.h"
#include "trader/trader.h"

static void usage() {
    std::cerr << "usage: paper_trader --tiger-config <file> [--conf <paper_trader.conf>] [--send | --status]\n"
                 "  default is a DRY RUN: the order is printed, not sent.\n"
                 "  --send    submit the order to the Tiger PAPER account\n"
                 "  --status  show the position and the last 7 days of orders, then stop\n"
                 "  Kill switch: create the file named by kill_switch in the config (default KILL_SWITCH) to block all orders.\n";
}

// Current Singapore time (UTC+8, no daylight saving) from the system clock.
static Now singaporeNow() {
    long long secs = static_cast<long long>(std::time(nullptr)) + 8LL * 3600;
    long days = static_cast<long>(secs / 86400);
    Now n;
    n.today = Date::fromDaysSinceEpoch(days);
    n.minuteOfDay = static_cast<int>((secs % 86400) / 60);
    return n;
}

int main(int argc, char** argv) {
    std::string tigerConfig, confPath = "paper_trader.conf";
    bool send = false, status = false;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto next = [&](std::string& dst) {
            if (i + 1 >= argc) { usage(); std::exit(2); }
            dst = argv[++i];
        };
        if (a == "--tiger-config") next(tigerConfig);
        else if (a == "--conf") next(confPath);
        else if (a == "--send") send = true;
        else if (a == "--status") status = true;
        else { usage(); return 2; }
    }
    if (tigerConfig.empty() || (send && status)) { usage(); return 2; }

    try {
        TraderConfig cfg = loadTraderConfig(confPath);
        Now now = singaporeNow();

        // Every line goes to the screen and to logs/paper_trader.log.
        std::filesystem::create_directories("logs");
        std::ofstream logFile("logs/paper_trader.log", std::ios::app);
        LogFn log = [&](const std::string& line) {
            std::printf("%s\n", line.c_str());
            char stamp[32];
            std::snprintf(stamp, sizeof(stamp), "%s %02d:%02d SGT", now.today.toString().c_str(), now.minuteOfDay / 60, now.minuteOfDay % 60);
            logFile << stamp << "  " << line << "\n";
            logFile.flush();
        };

        TigerPaperGateway gateway(tigerConfig);

        if (status) {
            PaperCheck pc = gateway.checkPaper();
            log(std::string("paper account confirmed: ") + (pc.confirmed ? "YES" : "NO") + " (" + pc.reason + ")");
            log("position in " + cfg.tradeSymbol + ": " + std::to_string(gateway.position(cfg.tradeSymbol)) + " shares");
            auto orders = gateway.recentOrders(now.today.plusDays(-7));
            if (orders.empty()) log("no orders in the last 7 days");
            for (const auto& o : orders)
                log("order " + o.id + ": " + o.action + " " + std::to_string(o.quantity) + " " + o.symbol + ", " + o.status + ", filled " +
                    std::to_string(o.filled) + "/" + std::to_string(o.quantity) + ", opened " + o.openDate.toString() +
                    (o.mark.empty() ? "" : ", tag " + o.mark) + (o.reason.empty() ? "" : ", reason: " + o.reason));
            return 0;
        }

        OrderJournal journal(cfg.journalPath);
        RunReport r = runOnce(cfg, gateway, journal, now, send, log, [] { std::this_thread::sleep_for(std::chrono::seconds(2)); });
        return r.exitCode();
    } catch (const std::exception& e) {
        std::cerr << "error: " << e.what() << "\n";
        return 1;
    }
}
