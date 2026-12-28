#pragma once
#include <deque>

// Trend following: buy when price breaks above its long-term average, sell when
// it falls below. The 1% buffer stops us flip-flopping when price hovers near
// the average.
//
// This class is PURE LOGIC: no files, no network, no broker, no clock. The same
// class is used by the backtester and the paper trader.

enum class Action { None, Buy, Sell };

struct StrategyConfig {
    int window = 200;      // number of closes in the simple average
    double buffer = 0.01;  // 1% band around the average
    int size = 10;         // shares per trade (read by whoever places orders)
};

class Strategy {
public:
    explicit Strategy(StrategyConfig cfg = {});

    // Call once per day AFTER that day's close is known, with that close and
    // whether we currently hold the position. The returned action is meant to
    // be executed at the NEXT day's open (the broker decides the fill price).
    //
    // The caller passes `holding` in because the strategy does not own the
    // position: the backtester gets it from SimBroker, the paper trader from
    // Tiger. That keeps this class shareable.
    //
    // It only ever sees closes up to today, so it cannot look into the future.
    Action onClose(double close, bool holding);

    const StrategyConfig& config() const { return cfg_; }

private:
    StrategyConfig cfg_;
    std::deque<double> closes_;  // the most recent `window` closes, today included
};
