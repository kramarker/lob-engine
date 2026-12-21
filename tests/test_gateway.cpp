#include <gtest/gtest.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <variant>
#include <vector>

#include "lob/gateway.hpp"
#include "lob/protocol.hpp"

namespace {

using lob::Gateway;
using lob::Journal;
using Lines = std::vector<std::string>;

// ------------------------------------------------------------------ protocol parsing

lob::RejectReason reject_of(std::string_view line) {
  const auto r = lob::parse_command(line);
  EXPECT_TRUE(std::holds_alternative<lob::ParseError>(r)) << line;
  return std::get<lob::ParseError>(r).reason;
}

TEST(Protocol, ParsesNewOrderAndRoundTripsCanonicalForm) {
  const auto r = lob::parse_command("  NEW 42 BUY LIMIT IOC 101 7\r");
  ASSERT_TRUE(std::holds_alternative<lob::NewCommand>(r));
  auto cmd = std::get<lob::NewCommand>(r);
  EXPECT_EQ(cmd.order.id, 42u);
  EXPECT_EQ(cmd.order.side, lob::Side::Buy);
  EXPECT_EQ(cmd.order.tif, lob::TimeInForce::IOC);
  EXPECT_EQ(cmd.order.price, 101);
  EXPECT_EQ(cmd.order.quantity, 7u);
  EXPECT_EQ(lob::format_command(cmd), "NEW 42 BUY LIMIT IOC 101 7");
}

TEST(Protocol, BlankAndCommentLinesAreIgnored) {
  EXPECT_TRUE(std::holds_alternative<lob::EmptyLine>(lob::parse_command("")));
  EXPECT_TRUE(std::holds_alternative<lob::EmptyLine>(lob::parse_command("   \t")));
  EXPECT_TRUE(
      std::holds_alternative<lob::EmptyLine>(lob::parse_command("# NEW 1 BUY LIMIT GTC 1 1")));
}

TEST(Protocol, RejectsMalformedInputWithSpecificReasons) {
  using R = lob::RejectReason;
  EXPECT_EQ(reject_of("MODIFY 1 2"), R::UnknownCommand);
  EXPECT_EQ(reject_of("new 1 BUY LIMIT GTC 100 1"),
            R::UnknownCommand);  // keywords are case-sensitive
  EXPECT_EQ(reject_of("NEW 1 BUY LIMIT GTC 100"), R::WrongFieldCount);
  EXPECT_EQ(reject_of("CANCEL"), R::WrongFieldCount);
  EXPECT_EQ(reject_of("NEW x BUY LIMIT GTC 100 1"), R::BadId);
  EXPECT_EQ(reject_of("NEW -1 BUY LIMIT GTC 100 1"), R::BadId);
  EXPECT_EQ(reject_of("NEW 99999999999999999999 BUY LIMIT GTC 100 1"), R::BadId);  // > uint64
  EXPECT_EQ(reject_of("NEW 1 HOLD LIMIT GTC 100 1"), R::BadSide);
  EXPECT_EQ(reject_of("NEW 1 BUY STOP GTC 100 1"), R::BadType);
  EXPECT_EQ(reject_of("NEW 1 BUY LIMIT DAY 100 1"), R::BadTif);
  EXPECT_EQ(reject_of("NEW 1 BUY MARKET GTC 0 1"), R::MarketGtc);
  EXPECT_EQ(reject_of("NEW 1 BUY LIMIT GTC 0 1"), R::BadPrice);
  EXPECT_EQ(reject_of("NEW 1 BUY LIMIT GTC 10.5 1"), R::BadPrice);
  EXPECT_EQ(reject_of("NEW 1 BUY LIMIT GTC 100 0"), R::BadQuantity);  // engine would accept this
  EXPECT_EQ(reject_of("NEW 1 BUY LIMIT GTC 100 5x"), R::BadQuantity);
}

TEST(Protocol, RejectNamesTheIdWhenItParsed) {
  const auto r = std::get<lob::ParseError>(lob::parse_command("NEW 9 BUY LIMIT GTC 100 0"));
  EXPECT_TRUE(r.has_id);
  EXPECT_EQ(r.id, 9u);
}

