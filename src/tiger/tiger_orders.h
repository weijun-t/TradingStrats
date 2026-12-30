// The real OrderGateway: Tiger PAPER account. tiger_orders.cpp is the ONLY file in the project
// that can send an order, and it sends one only after the API confirms the account is PAPER
// (checked again on every single order, never cached).
//
// There is no cancel, modify, or any other order function here, and no live-trading option.
#pragma once
#include <memory>
#include <string>
#include "tiger_reader.h"
#include "trader/trader.h"

class TigerPaperGateway : public OrderGateway {
public:
    explicit TigerPaperGateway(const std::string& propsPath, bool grabQuotePermission = false);
    ~TigerPaperGateway() override;

    PaperCheck checkPaper() override;
    long long position(const std::string& symbol) override;
    std::vector<TigerOrder> recentOrders(Date since) override;
    std::vector<Bar> dailyBars(const std::string& symbol, Date from, Date to) override;
    std::string placeOrder(const OrderRequest& request) override;

private:
    std::unique_ptr<TigerReader> reader_;
};
