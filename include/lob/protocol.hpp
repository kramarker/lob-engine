#pragma once

#include <string>
#include <string_view>
#include <variant>

#include "lob/order.hpp"
#include "lob/types.hpp"

// Line-oriented text protocol for the order-entry gateway.
//
// One command per line, whitespace-separated, case-sensitive keywords:
//
//   NEW <id> <BUY|SELL> <LIMIT|MARKET> <GTC|IOC|FOK> <price> <qty>
//   CANCEL <id>
//   BOOK
//
// Blank lines and lines starting with '#' are ignored. Prices are integer ticks; a MARKET order
// still carries a price field (conventionally 0), which the engine ignores. Parsing is purely
// syntactic: it checks shape, keywords and number ranges. Rules that need state (duplicate IDs,
// unknown IDs) belong to the gateway.

namespace lob {

struct NewCommand {
  Order order;
};

struct CancelCommand {
  OrderId id{};
};

struct BookCommand {};

