#pragma once
#include <optional>
#include <string>
#include <vector>
#include "bar.h"
#include "broker.h"
#include "costs.h"

struct Fill {
    Date date;
    Side side = Side::Buy;
    double shares = 0;
    double price = 0;  // price actually paid/received, slippage included
    double cost = 0;   // fees + GST for this order
};

// Simulated broker for backtests: it keeps cash and shares, and fills orders at
// the open price of the bar it is given, adjusted for slippage and charged fees.
class SimBroker : public Broker {
public:
    // slippage: fraction, e.g. 0.0005 = 0.05%. Buys fill HIGHER, sells LOWER.
    SimBroker(double initialCash, CostModel costs, double slippage);

    double position() const override { return position_; }

    // Queue one order, to be filled by the next executeAtOpen(). Only one order
    // may be pending at a time.
    void placeOrder(Side side, double shares) override;

    // RESEARCH ONLY: buy "S$value worth" at whatever the fill price turns out to be
    // (so shares = value / price, usually fractional). Real orders are whole shares.
    void placeBuyNotional(double value);

    bool hasPending() const { return pending_.has_value(); }

    // Fill the pending order (if any) at bar.open. Returns the fill, or nothing if
    // there was no order or it was rejected (e.g. not enough cash; see rejections()).
    std::optional<Fill> executeAtOpen(const Bar& bar);

    // Pay `perShare` for each share held right now. Returns the cash credited.
    double creditDividend(double perShare);

    // What selling everything at `price` would cost on top of the price: the
    // slippage plus the fees. Used to value a position that is still open.
    double estimatedExitCost(double price) const;
    // Cash we would get from selling everything at `price` (slippage and fees taken off).
    double liquidationValue(double price) const;

    double cash() const { return cash_; }
    // Plain mark-to-market (cash + shares x price), no exit costs. Used for the daily equity curve.
    double equity(double price) const { return cash_ + position_ * price; }
    const std::vector<Fill>& fills() const { return fills_; }
    const std::vector<std::string>& rejections() const { return rejections_; }

private:
    struct Order { Side side; double shares; double notional; };  // notional > 0: size by value
    double cash_;
    CostModel costs_;
    double slippage_;
    double position_ = 0;
    std::optional<Order> pending_;
    std::vector<Fill> fills_;
    std::vector<std::string> rejections_;
};
