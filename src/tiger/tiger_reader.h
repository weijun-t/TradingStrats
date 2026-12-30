// READ-ONLY view of a Tiger Brokers account and its market data.
//
// This header uses only plain C++ types: nothing from the Tiger SDK leaks out of it.
// That keeps Strategy / Backtester independent of the SDK, and it means the rules in
// here (paper-account check, config-location check, bar comparison) can be unit tested
// without a network or credentials.
//
// There is deliberately NO order function anywhere in this module. Phase 5 adds order
// code in its own files.
#pragma once
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
#include "bar.h"
#include "date.h"

class TigerError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// ---------- Pure rules (no SDK, no network) ----------

// "12345678901234567" -> "*************4567". Account numbers are not printed in full.
std::string maskAccount(const std::string& account);

// Tiger's Python SDK treats an all-digit account number of 17+ digits as a paper account.
// That is only a naming habit, NOT proof, so it is shown for information and never used
// to allow anything.
bool looksLikePaperNumber(const std::string& account);

struct PaperCheck {
    bool confirmed = false;   // true ONLY if the API itself says this account is PAPER
    std::string reason;       // always filled in, explains the verdict
};

// The one rule Phase 5 relies on. `apiAccounts` is what the API's account list returned,
// as (account number, accountType) pairs. Confirmed only if the configured account is in
// that list and its accountType is "PAPER" (any letter case). Anything else, including a
// missing list or an empty accountType, is NOT confirmed.
PaperCheck judgePaper(const std::string& configuredAccount,
                      const std::vector<std::pair<std::string, std::string>>& apiAccounts);

// The credentials file must live outside the repository. Returns "" if the path is fine,
// otherwise a message saying why it was refused. A file counts as inside a repository if
// it, or any parent folder, contains a ".git" entry.
std::string configLocationProblem(const std::string& propsPath);

// ---------- What the API gives back ----------

struct TigerAccount {
    std::string maskedAccount;
    std::string apiAccountType;   // "" if the API did not return one for this account
    PaperCheck paper;
    bool numberLooksPaper = false;
};

struct TigerCash {
    std::string currency;
    std::string category;         // segment category, e.g. securities
    double cashBalance = 0;
    double buyingPower = 0;
    double grossPositionValue = 0;
};

struct TigerPosition {
    std::string symbol;
    std::string market;
    std::string currency;
    long long quantity = 0;
    double averageCost = 0;
    double latestPrice = 0;
    double marketValue = 0;
    double unrealizedPnl = 0;
};

// One order as Tiger reports it (any state). `mark` is the free-text tag we put on our own
// orders (see trader.h); it is how we recognise an order as ours after a restart.
struct TigerOrder {
    std::string id;
    std::string symbol;       // as Tiger prints it
    std::string action;       // "BUY" / "SELL"
    long long quantity = 0;
    long long filled = 0;
    std::string status;       // e.g. Submitted, PartiallyFilled, Filled, Cancelled ...
    std::string mark;
    Date openDate;            // Singapore date the order was opened
    std::string reason;       // failure text from Tiger, if any
};

enum class BarRight { Adjusted, Raw };   // Adjusted = Tiger's forward adjustment (BR)

// Connects with the credentials in `propsPath` (a tiger_openapi_config.properties file).
// Every method only READS. Methods throw TigerError with a message that never contains
// the private key.
class TigerReader {
public:
    // grabQuotePermission=false (default): do not take the market-data permission away
    // from another login of the same account. Only set it to true if quotes are refused.
    explicit TigerReader(const std::string& propsPath, bool grabQuotePermission = false);
    ~TigerReader();
    TigerReader(const TigerReader&) = delete;
    TigerReader& operator=(const TigerReader&) = delete;

    TigerAccount account();
    std::vector<TigerCash> cash();
    std::vector<TigerPosition> positions();

    // Daily bars for `symbol` between the two dates (inclusive). Dates are Singapore dates.
    std::vector<Bar> dailyBars(const std::string& symbol, Date from, Date to, BarRight right);

    // Every order opened on or after `since` (a Singapore date), in any state. Throws TigerError if
    // the answer cannot be read completely: a partial list would make duplicate checks unsafe.
    std::vector<TigerOrder> orders(Date since);

    // --- diagnostics (read-only) ---
    // Tiger's contract record for a stock (lot size, order types it accepts, ...), as JSON text.
    std::string contractInfo(const std::string& symbol);
    // The market-data permissions of this login, as the server's JSON text.
    std::string quotePermissions();
    // Asks Tiger for its symbol list of `market` ("SG", "US", "ALL", ...) and returns the entries
    // (as JSON text) that contain `needle`, ignoring letter case. `totalEntries` gets the size of
    // the whole list, so "0" tells you the market returned nothing at all.
    std::vector<std::string> searchSymbols(const std::string& market, const std::string& needle, size_t& totalEntries);

private:
    friend class TigerPaperGateway;   // the only other class that may use the session (tiger_orders.cpp)
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
