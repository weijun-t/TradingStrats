#include "strategy.h"
#include <stdexcept>

Strategy::Strategy(StrategyConfig cfg) : cfg_(cfg) {
    if (cfg_.window < 1) throw std::invalid_argument("window must be >= 1");
    if (cfg_.buffer < 0) throw std::invalid_argument("buffer must be >= 0");
    if (cfg_.size < 1) throw std::invalid_argument("size must be >= 1");
}

Action Strategy::onClose(double close, bool holding) {
    // Keep only the latest `window` closes (today's included).
    closes_.push_back(close);
    if (static_cast<int>(closes_.size()) > cfg_.window) closes_.pop_front();

    // Warm-up: not enough history for a full average, so never signal.
    if (static_cast<int>(closes_.size()) < cfg_.window) return Action::None;

    // Re-add all closes each day instead of keeping a running total. It is
    // slower on paper but trivially correct (no drifting rounding error), and
    // 200 additions a day is nothing.
    double sum = 0;
    for (double c : closes_) sum += c;
    const double average = sum / cfg_.window;

    // Strict comparisons: a close exactly ON the band does nothing.
    if (!holding && close > average * (1.0 + cfg_.buffer)) return Action::Buy;
    if (holding && close < average * (1.0 - cfg_.buffer)) return Action::Sell;
    return Action::None;
}
