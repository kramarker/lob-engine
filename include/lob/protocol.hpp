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

struct EmptyLine {};

// Why a line was rejected. Each value maps to the wire token returned by to_string().
enum class RejectReason {
  UnknownCommand,
  WrongFieldCount,
  BadId,
  BadSide,
  BadType,
  BadTif,
  BadPrice,
  BadQuantity,
  MarketGtc,    // a market order can never rest, so GTC is contradictory
  DuplicateId,  // gateway: the ID was already used in this session
  UnknownId,    // gateway: CANCEL of an ID that is not resting
};

const char* to_string(RejectReason r) noexcept;

struct ParseError {
  RejectReason reason;
  OrderId id{};  // filled in when the ID itself parsed, so the reject can name it
  bool has_id{false};
};

using ParseResult = std::variant<NewCommand, CancelCommand, BookCommand, EmptyLine, ParseError>;

ParseResult parse_command(std::string_view line);

// Canonical text for an accepted command; this exact form is what the journal stores.
std::string format_command(const NewCommand& cmd);
std::string format_command(const CancelCommand& cmd);

}  // namespace lob
