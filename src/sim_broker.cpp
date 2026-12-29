#include "sim_broker.h"
#include <stdexcept>

SimBroker::SimBroker(double initialCash, CostModel costs, double slippage)
    : cash_(initialCash), costs_(costs), slippage_(slippage) {
    if (initialCash < 0) throw std::invalid_argument("initial cash must be >= 0");
    if (slippage < 0) throw std::invalid_argument("slippage must be >= 0");
}

void SimBroker::placeOrder(Side side, double shares) {
    if (!(shares > 0)) throw std::invalid_argument("order size must be > 0");
    if (pending_) throw std::logic_error("an order is already pending");
    pending_ = Order{side, shares, 0.0};
}

void SimBroker::placeBuyNotional(double value) {
    if (!(value > 0)) throw std::invalid_argument("order value must be > 0");
    if (pending_) throw std::logic_error("an order is already pending");
    pending_ = Order{Side::Buy, 0.0, value};
}

std::optional<Fill> SimBroker::executeAtOpen(const Bar& bar) {
    if (!pending_) return std::nullopt;
    const Order order = *pending_;
    pending_.reset();

    const bool buy = order.side == Side::Buy;
    const double price = bar.open * (buy ? 1.0 + slippage_ : 1.0 - slippage_);
    const double shares = order.notional > 0 ? order.notional / price : order.shares;
    const double value = price * shares;
    const double cost = costs_.orderCost(value);

    // Reject (do not partially fill) orders we cannot afford or cannot deliver.
    if (buy && value + cost > cash_) {
        rejections_.push_back(bar.date.toString() + ": buy rejected, not enough cash");
        return std::nullopt;
    }
    if (!buy && shares > position_) {
        rejections_.push_back(bar.date.toString() + ": sell rejected, not enough shares");
        return std::nullopt;
    }

    if (buy) {
        cash_ -= value + cost;
        position_ += shares;
    } else {
        cash_ += value - cost;
        position_ -= shares;
    }
    Fill f{bar.date, order.side, shares, price, cost};
    fills_.push_back(f);
    return f;
}

double SimBroker::creditDividend(double perShare) {
    const double amount = perShare * position_;
    cash_ += amount;
    return amount;
}

double SimBroker::liquidationValue(double price) const {
    if (position_ <= 0) return 0.0;
    const double value = position_ * price * (1.0 - slippage_);
    return value - costs_.orderCost(value);
}

double SimBroker::estimatedExitCost(double price) const {
    return position_ * price - liquidationValue(price);
}
