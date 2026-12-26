#include "lob/protocol.hpp"

#include <charconv>
#include <string>
#include <system_error>
#include <vector>

namespace lob {

namespace {

std::vector<std::string_view> split(std::string_view line) {
  std::vector<std::string_view> out;
  std::size_t i = 0;
  while (i < line.size()) {
    while (i < line.size() && (line[i] == ' ' || line[i] == '\t' || line[i] == '\r')) {
      ++i;
    }
    const std::size_t start = i;
    while (i < line.size() && line[i] != ' ' && line[i] != '\t' && line[i] != '\r') {
      ++i;
    }
    if (i > start) {
      out.push_back(line.substr(start, i - start));
    }
  }
  return out;
}

// Parses the whole token as a number of type T; rejects empty input, signs where T is unsigned,
// trailing junk ("12x") and out-of-range values.
template <class T>
bool parse_number(std::string_view token, T& out) {
  if (token.empty()) {
    return false;
  }
  const char* first = token.data();
  const char* last = token.data() + token.size();
  const auto [ptr, ec] = std::from_chars(first, last, out);
  return ec == std::errc{} && ptr == last;
}

const char* side_token(Side s) {
  return s == Side::Buy ? "BUY" : "SELL";
}
const char* type_token(OrderType t) {
  return t == OrderType::Limit ? "LIMIT" : "MARKET";
}
const char* tif_token(TimeInForce t) {
  switch (t) {
    case TimeInForce::GTC:
      return "GTC";
    case TimeInForce::IOC:
      return "IOC";
    case TimeInForce::FOK:
      return "FOK";
  }
  return "?";
}

}  // namespace

const char* to_string(RejectReason r) noexcept {
  switch (r) {
    case RejectReason::UnknownCommand:
      return "UNKNOWN_COMMAND";
    case RejectReason::WrongFieldCount:
      return "WRONG_FIELD_COUNT";
    case RejectReason::BadId:
      return "BAD_ID";
    case RejectReason::BadSide:
      return "BAD_SIDE";
    case RejectReason::BadType:
      return "BAD_TYPE";
    case RejectReason::BadTif:
      return "BAD_TIF";
    case RejectReason::BadPrice:
      return "BAD_PRICE";
    case RejectReason::BadQuantity:
      return "BAD_QUANTITY";
    case RejectReason::MarketGtc:
      return "MARKET_GTC";
    case RejectReason::DuplicateId:
      return "DUPLICATE_ID";
    case RejectReason::UnknownId:
      return "UNKNOWN_ID";
  }
  return "UNKNOWN";
}

ParseResult parse_command(std::string_view line) {
  const std::vector<std::string_view> f = split(line);
  if (f.empty() || f[0].front() == '#') {
    return EmptyLine{};
  }

  if (f[0] == "BOOK") {
    if (f.size() != 1)
      return ParseError{RejectReason::WrongFieldCount};
    return BookCommand{};
  }

  if (f[0] == "CANCEL") {
    if (f.size() != 2)
      return ParseError{RejectReason::WrongFieldCount};
    OrderId id{};
    if (!parse_number(f[1], id))
      return ParseError{RejectReason::BadId};
    return CancelCommand{id};
  }

  if (f[0] != "NEW") {
    return ParseError{RejectReason::UnknownCommand};
  }
  if (f.size() != 7) {
    return ParseError{RejectReason::WrongFieldCount};
  }

  Order o{};
  if (!parse_number(f[1], o.id))
    return ParseError{RejectReason::BadId};
  const auto fail = [&](RejectReason r) { return ParseError{r, o.id, true}; };

  if (f[2] == "BUY") {
    o.side = Side::Buy;
  } else if (f[2] == "SELL") {
    o.side = Side::Sell;
  } else {
    return fail(RejectReason::BadSide);
  }

  if (f[3] == "LIMIT") {
    o.type = OrderType::Limit;
  } else if (f[3] == "MARKET") {
    o.type = OrderType::Market;
  } else {
    return fail(RejectReason::BadType);
  }

  if (f[4] == "GTC") {
    o.tif = TimeInForce::GTC;
  } else if (f[4] == "IOC") {
    o.tif = TimeInForce::IOC;
  } else if (f[4] == "FOK") {
    o.tif = TimeInForce::FOK;
  } else {
    return fail(RejectReason::BadTif);
  }
  if (o.type == OrderType::Market && o.tif == TimeInForce::GTC) {
    return fail(RejectReason::MarketGtc);
  }

  if (!parse_number(f[5], o.price) || (o.type == OrderType::Limit && o.price <= 0)) {
    return fail(RejectReason::BadPrice);
  }
  if (!parse_number(f[6], o.quantity) || o.quantity == 0) {
    return fail(RejectReason::BadQuantity);
  }
  return NewCommand{o};
}

std::string format_command(const NewCommand& cmd) {
  const Order& o = cmd.order;
  return "NEW " + std::to_string(o.id) + ' ' + side_token(o.side) + ' ' + type_token(o.type) + ' ' +
         tif_token(o.tif) + ' ' + std::to_string(o.price) + ' ' + std::to_string(o.quantity);
}

std::string format_command(const CancelCommand& cmd) {
  return "CANCEL " + std::to_string(cmd.id);
}

}  // namespace lob
