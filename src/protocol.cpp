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
