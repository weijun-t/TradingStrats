// Order placement on the Tiger PAPER account. Calls checked against the SDK headers (v1.5.2):
//   ContractUtil::stock_contract, OrderUtil::market_order, Order::user_mark / time_in_force,
//   TradeClient::place_order (the demo reads the new order's id from res["id"]).
#include "tiger_orders.h"

#include <exception>

#include "tigerapi/contract_util.h"
#include "tigerapi/order_util.h"
#include "tiger_impl.h"

using namespace TIGER_API;

TigerPaperGateway::TigerPaperGateway(const std::string& propsPath, bool grabQuotePermission)
    : reader_(new TigerReader(propsPath, grabQuotePermission)) {}

TigerPaperGateway::~TigerPaperGateway() = default;

PaperCheck TigerPaperGateway::checkPaper() { return reader_->account().paper; }

long long TigerPaperGateway::position(const std::string& symbol) {
    // Tiger may print the same SGX stock as "D05" or "D05.SI"; compare in a normalised form.
    const std::string want = normalizeSymbol(symbol);
    long long total = 0;
    for (const auto& p : reader_->positions())
        if (normalizeSymbol(p.symbol) == want) total += p.quantity;
    return total;
}

std::vector<TigerOrder> TigerPaperGateway::recentOrders(Date since) { return reader_->orders(since); }

std::vector<Bar> TigerPaperGateway::dailyBars(const std::string& symbol, Date from, Date to) {
    // Tiger's forward-adjusted series, so the 200-day average has no jump at a bonus issue or split.
    return reader_->dailyBars(symbol, from, to, BarRight::Adjusted);
}

std::string TigerPaperGateway::placeOrder(const OrderRequest& req) {
    // Defence in depth: the trader already checked, but the check is repeated here, right before
    // the order leaves, and it asks the API again.
    PaperCheck paper = reader_->account().paper;
    if (!paper.confirmed) throw TigerError("refusing to send an order: " + paper.reason);
    if (req.quantity <= 0) throw TigerError("refusing to send an order with a non-positive quantity");
    if (req.orderType != "MKT") throw TigerError("only market orders are supported");

    auto wide = [](const std::string& s) { return utility::conversions::to_string_t(s); };
    try {
        Contract contract = ContractUtil::stock_contract(wide(req.symbol), wide(req.currency));
        Order order = OrderUtil::market_order(wide(reader_->impl_->account), contract,
                                              req.side == Side::Buy ? U("BUY") : U("SELL"), static_cast<long>(req.quantity));
        order.time_in_force = wide(req.timeInForce);
        order.user_mark = wide(req.mark);
        order.outside_rth = false;
        web::json::value res = reader_->impl_->trade->place_order(order);
        if (res.is_object() && res.has_field(U("id")) && res.at(U("id")).is_number())
            return std::to_string(res.at(U("id")).as_number().to_uint64());
        return std::to_string(order.id);
    } catch (const std::exception& e) {
        throw TigerError(std::string("place_order failed: ") + e.what());
    }
}
