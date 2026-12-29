#pragma once

// Singapore broker/exchange fees charged on EACH order (a buy and a sell are two orders).
// Defaults are the schedule you gave me. Rates are fractions (0.0003 = 0.03%).
//
//   commission   = max(0.03% of value, S$0.99)
//   platform fee = max(0.03% of value, S$1.00)
//   SGX trading fee = 0.0075% of value
//   clearing fee    = 0.0325% of value
//   GST = gstRate x (all four fees above)
//
// ASSUMPTION: GST applies to all four fees. Please check that against your
// broker's fee page. The default 7% was Singapore's GST rate during 2016-2021
// (it is 9% since 2024), so it suits this backtest period. Change it with --gst.
struct CostModel {
    double commissionRate = 0.0003;
    double commissionMin = 0.99;
    double platformRate = 0.0003;
    double platformMin = 1.00;
    double tradingFeeRate = 0.000075;
    double clearingFeeRate = 0.000325;
    double gstRate = 0.07;

    // Total cost in S$ of one order worth `notional` (shares x price).
    double orderCost(double notional) const;
};
