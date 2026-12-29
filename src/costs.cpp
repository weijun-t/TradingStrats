#include "costs.h"
#include <algorithm>

double CostModel::orderCost(double notional) const {
    const double commission = std::max(notional * commissionRate, commissionMin);
    const double platform = std::max(notional * platformRate, platformMin);
    const double trading = notional * tradingFeeRate;
    const double clearing = notional * clearingFeeRate;
    const double fees = commission + platform + trading + clearing;
    return fees * (1.0 + gstRate);
}
