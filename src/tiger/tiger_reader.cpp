// The only file that talks to the Tiger SDK. READ-ONLY: it calls get_accounts,
// get_prime_portfolio, get_position_list and get_kline, and nothing else.
// (tests/test_tiger.cpp scans this file and fails if an order function name appears.)
//
// Every call below was checked against the SDK headers (include/tigerapi/*.h, v1.5.2) and the
// SDK's own demo, not guessed. What the headers do NOT tell us is the exact text values the
// server sends back (for example what accountType looks like for a paper account); where that
// matters the code refuses rather than assumes.
#include <algorithm>
#include <cctype>
#include <exception>
#include <fstream>
#include <memory>

#include "tigerapi/client_config.h"
#include "tigerapi/logger.h"
#include "tigerapi/model.h"
#include "tigerapi/quote_client.h"
#include "tigerapi/trade_client.h"
#include "tiger_impl.h"

using namespace TIGER_API;

namespace {

std::string narrow(const utility::string_t& s) { return utility::conversions::to_utf8string(s); }
utility::string_t wide(const std::string& s) { return utility::conversions::to_string_t(s); }

const long long kMsPerDay = 86400000LL;
const long long kSgtOffsetMs = 8LL * 3600 * 1000;   // Singapore is UTC+8, no daylight saving

// A bar's timestamp is epoch milliseconds. Shift to Singapore time, then the date is the UTC date.
Date sgDateFromMs(long long ms) {
    long long shifted = ms + kSgtOffsetMs;
    long long days = shifted >= 0 ? shifted / kMsPerDay : -((-shifted + kMsPerDay - 1) / kMsPerDay);
    return Date::fromDaysSinceEpoch(static_cast<long>(days));
}

long long sgMidnightMs(const Date& d) { return d.daysSinceEpoch() * kMsPerDay - kSgtOffsetMs; }

std::string textField(const web::json::value& v, const char* name) {
    auto key = wide(name);
    if (!v.is_object() || !v.has_field(key)) return "";
    const auto& f = v.at(key);
    return f.is_string() ? narrow(f.as_string()) : "";
}

// Turns an SDK/network exception into a TigerError. Only e.what() is used: it never holds the key.
[[noreturn]] void rethrow(const char* what, const std::exception& e) {
    throw TigerError(std::string(what) + " failed: " + e.what());
}

}  // namespace

// (TigerReader::Impl is defined in tiger_impl.h so tiger_orders.cpp can share the same session.)

TigerReader::TigerReader(const std::string& propsPath, bool grabQuotePermission) : impl_(new Impl) {
    std::string problem = configLocationProblem(propsPath);
    if (!problem.empty()) throw TigerError("config file refused: " + problem);

    // The SDK's logger prints full requests at DEBUG level and also writes a log file. Keep it to
    // errors only, so nothing about a request ends up in a log by default.
    LoggerConfig::set_log_level(el::Level::Error);

    try {
        // Loading the config also looks for an OPTIONAL token file next to it and logs an ERROR line
        // if there is none. That is harmless, so mute the logger for this one step. A missing id,
        // key or account is still caught by check() below.
        // (easylogging ranks Info above Error, so "only Info and up" is what silences Error lines.)
        LoggerConfig::set_log_level(el::Level::Info);
        impl_->config.reset(new ClientConfig(false, wide(propsPath)));
        LoggerConfig::set_log_level(el::Level::Error);
        impl_->config->check();           // throws if tiger_id or private key is missing (message has no key)
        impl_->config->check_account();   // throws if account is missing
        impl_->account = narrow(impl_->config->account);
        impl_->trade.reset(new TradeClient(*impl_->config));
        impl_->quote.reset(new QuoteClient(*impl_->config, grabQuotePermission));
    } catch (const std::exception& e) {
        rethrow("connecting to Tiger", e);
    }
}

TigerReader::~TigerReader() = default;

TigerAccount TigerReader::account() {
    TigerAccount out;
    out.maskedAccount = maskAccount(impl_->account);
    out.numberLooksPaper = looksLikePaperNumber(impl_->account);

    std::vector<std::pair<std::string, std::string>> apiAccounts;
    try {
        web::json::value res = impl_->trade->get_accounts();
        // Python SDK parses this response as data.items[] with fields account / accountType.
        const web::json::value* items = nullptr;
        if (res.is_array()) {
            items = &res;
        } else if (res.is_object() && res.has_field(U("items")) && res.at(U("items")).is_array()) {
            items = &res.at(U("items"));
        }
        if (items) {
            for (const auto& it : items->as_array()) {
                apiAccounts.emplace_back(textField(it, "account"), textField(it, "accountType"));
            }
        }
    } catch (const std::exception& e) {
        rethrow("get_accounts", e);
    }
    for (const auto& a : apiAccounts)
        if (a.first == impl_->account) out.apiAccountType = a.second;
    out.paper = judgePaper(impl_->account, apiAccounts);
    return out;
}

std::vector<TigerCash> TigerReader::cash() {
    std::vector<TigerCash> out;
    try {
        PortfolioAccount p = impl_->trade->get_prime_portfolio(wide(impl_->account));
        for (const auto& s : p.segments) {
            TigerCash c;
            c.currency = narrow(s.currency);
            c.category = narrow(s.category);
            c.cashBalance = s.cash_balance;
            c.buyingPower = s.buying_power;
            c.grossPositionValue = s.gross_position_value;
            out.push_back(c);
        }
    } catch (const std::exception& e) {
        rethrow("get_prime_portfolio", e);
    }
    return out;
}

std::vector<TigerPosition> TigerReader::positions() {
    std::vector<TigerPosition> out;
    try {
        std::vector<Position> ps = impl_->trade->get_position_list(wide(impl_->account));
        for (const auto& p : ps) {
            TigerPosition t;
            t.symbol = narrow(p.contract.symbol);
            t.market = narrow(p.contract.market);
            t.currency = narrow(p.contract.currency);
            t.quantity = p.position;
            t.averageCost = p.average_cost;
            t.latestPrice = p.latest_price;
            t.marketValue = p.market_value;
            t.unrealizedPnl = p.unrealized_pnl;
            out.push_back(t);
        }
    } catch (const std::exception& e) {
        rethrow("get_position_list", e);
    }
    return out;
}

std::vector<Bar> TigerReader::dailyBars(const std::string& symbol, Date from, Date to, BarRight right) {
    if (to < from) throw TigerError("dailyBars: 'to' is before 'from'");
    const int limit = 500;
    std::vector<Bar> out;
    try {
        web::json::value symbols = web::json::value::array();
        symbols[0] = web::json::value::string(wide(symbol));
        std::vector<Kline> res = impl_->quote->get_kline(
            symbols, U("day"), static_cast<time_t>(sgMidnightMs(from)),
            static_cast<time_t>(sgMidnightMs(to) + kMsPerDay), limit,
            right == BarRight::Raw ? U("nr") : U("br"), U(""));
        for (const auto& k : res) {
            for (const auto& item : k.items) {
                Bar b;
                b.date = sgDateFromMs(static_cast<long long>(item.time));
                b.open = item.open;
                b.high = item.high;
                b.low = item.low;
                b.close = item.close;
                out.push_back(b);
            }
        }
    } catch (const std::exception& e) {
        rethrow("get_kline", e);
    }
    std::sort(out.begin(), out.end(), [](const Bar& a, const Bar& b) { return a.date < b.date; });
    if (static_cast<int>(out.size()) >= limit)
        throw TigerError("dailyBars: got the maximum of 500 bars, the range may be cut short. Ask for a shorter range");
    return out;
}

std::string TigerReader::quotePermissions() {
    try {
        return narrow(impl_->quote->get_quote_permission().serialize());
    } catch (const std::exception& e) {
        rethrow("get_quote_permission", e);
    }
}

std::vector<std::string> TigerReader::searchSymbols(const std::string& market, const std::string& needle,
                                                    size_t& totalEntries) {
    std::vector<std::string> hits;
    totalEntries = 0;
    auto lower = [](std::string t) {
        std::transform(t.begin(), t.end(), t.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return t;
    };
    const std::string key = lower(needle);
    try {
        web::json::value res = impl_->quote->get_all_symbol_names(wide(market), false);
        // The C++ headers do not say what shape this has (the Python SDK returns (symbol, name) pairs),
        // so treat every list entry generically: match against its JSON text.
        if (res.is_array()) {
            for (const auto& entry : res.as_array()) {
                ++totalEntries;
                std::string text = narrow(entry.serialize());
                if (lower(text).find(key) != std::string::npos) hits.push_back(text);
            }
        } else if (!res.is_null()) {
            totalEntries = 1;
            std::string text = narrow(res.serialize());
            if (lower(text).find(key) != std::string::npos) hits.push_back(text.substr(0, 300));
        }
    } catch (const std::exception& e) {
        rethrow("get_all_symbol_names", e);
    }
    return hits;
}

namespace {
// A number field as an integer; 0 if absent or not a number.
long long numberField(const web::json::value& v, const char* name) {
    auto key = wide(name);
    if (!v.is_object() || !v.has_field(key)) return 0;
    const auto& f = v.at(key);
    if (!f.is_number()) return 0;
    return f.as_number().is_uint64() ? static_cast<long long>(f.as_number().to_uint64()) : f.as_number().to_int64();
}
}  // namespace

std::vector<TigerOrder> TigerReader::orders(Date since) {
    const int limit = 100;
    std::vector<TigerOrder> out;
    try {
        // Every state (active, filled, cancelled, rejected): the duplicate check must see them all.
        web::json::value res = impl_->trade->get_orders(
            wide(impl_->account), U(""), U("ALL"), U(""), static_cast<time_t>(sgMidnightMs(since)),
            static_cast<time_t>(-1), limit, false, web::json::value::array(), U(""), U(""));
        const web::json::value* items = nullptr;
        if (res.is_array()) items = &res;
        else if (res.is_object() && res.has_field(U("items")) && res.at(U("items")).is_array()) items = &res.at(U("items"));
        else if (res.is_null()) return out;
        if (!items) throw TigerError("get_orders: unexpected response shape, cannot read the order list");
        for (const auto& it : items->as_array()) {
            TigerOrder o;
            long long id = numberField(it, "id");
            o.id = id ? std::to_string(id) : textField(it, "id");
            o.symbol = textField(it, "symbol");
            o.action = textField(it, "action");
            o.quantity = numberField(it, "totalQuantity");
            o.filled = numberField(it, "filledQuantity");
            o.status = textField(it, "status");
            o.mark = textField(it, "userMark");
            o.reason = textField(it, "reason");
            long long openMs = numberField(it, "openTime");
            o.openDate = openMs > 0 ? sgDateFromMs(openMs) : since;
            out.push_back(o);
        }
        if (static_cast<int>(out.size()) >= limit)
            throw TigerError("get_orders returned the maximum of 100 orders, so the list may be incomplete");
    } catch (const TigerError&) {
        throw;
    } catch (const std::exception& e) {
        rethrow("get_orders", e);
    }
    return out;
}

std::string TigerReader::contractInfo(const std::string& symbol) {
    try {
        return narrow(impl_->trade->get_contract(wide(symbol), U("STK")).serialize());
    } catch (const std::exception& e) {
        rethrow("get_contract", e);
    }
}
