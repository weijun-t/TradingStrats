// INTERNAL header: the SDK session shared by tiger_reader.cpp and tiger_orders.cpp.
// Nothing outside src/tiger/ includes this, so the SDK stays out of the rest of the project.
#pragma once
#include <memory>
#include <string>

#include "tigerapi/client_config.h"
#include "tigerapi/logger.h"
#include "tigerapi/model.h"
#include "tigerapi/quote_client.h"
#include "tigerapi/trade_client.h"
#include "tiger_reader.h"

struct TigerReader::Impl {
    std::unique_ptr<TIGER_API::ClientConfig> config;
    std::unique_ptr<TIGER_API::TradeClient> trade;
    std::unique_ptr<TIGER_API::QuoteClient> quote;
    std::string account;
};
