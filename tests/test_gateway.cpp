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
  const auto& cmd = std::get<lob::NewCommand>(r);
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

// ------------------------------------------------------------------ gateway behaviour

TEST(Gateway, RestFillAndBookReport) {
  Gateway gw;
  EXPECT_EQ(gw.handle("NEW 1 SELL LIMIT GTC 101 5"), (Lines{"ACK 1 RESTING 5"}));
  EXPECT_EQ(gw.handle("NEW 2 SELL LIMIT GTC 102 5"), (Lines{"ACK 2 RESTING 5"}));
  EXPECT_EQ(gw.handle("NEW 3 BUY LIMIT GTC 102 7"),
            (Lines{"FILL 3 1 101 5", "FILL 3 2 102 2", "ACK 3 FILLED"}));
  EXPECT_EQ(gw.handle("BOOK"), (Lines{"BOOK bid=- ask=102x3 orders=1"}));
}

TEST(Gateway, AcknowledgementsByTimeInForce) {
  Gateway gw;
  gw.handle("NEW 1 SELL LIMIT GTC 100 4");
  EXPECT_EQ(gw.handle("NEW 2 BUY LIMIT GTC 100 6"), (Lines{"FILL 2 1 100 4", "ACK 2 RESTING 2"}));
  gw.handle("NEW 3 SELL LIMIT GTC 105 3");
  EXPECT_EQ(gw.handle("NEW 4 BUY LIMIT IOC 105 5"), (Lines{"FILL 4 3 105 3", "ACK 4 EXPIRED 2"}));
  gw.handle("NEW 5 SELL LIMIT GTC 106 3");
  EXPECT_EQ(gw.handle("NEW 6 BUY LIMIT FOK 106 5"), (Lines{"ACK 6 KILLED 5"}));  // book unchanged
  EXPECT_EQ(gw.handle("NEW 7 BUY MARKET IOC 0 10"), (Lines{"FILL 7 5 106 3", "ACK 7 EXPIRED 7"}));
}

TEST(Gateway, RejectsDuplicateIdsEvenAfterTheOriginalIsGone) {
  Gateway gw;
  gw.handle("NEW 7 BUY LIMIT GTC 100 1");
  EXPECT_EQ(gw.handle("NEW 7 BUY LIMIT GTC 101 1"), (Lines{"REJECT 7 DUPLICATE_ID"}));
  EXPECT_EQ(gw.book().resting_order_count(), 1u);
  gw.handle("CANCEL 7");
  // The engine alone would corrupt its index on a duplicate ID (see README "Known limitations");
  // the gateway prevents that by never accepting a used ID again.
  EXPECT_EQ(gw.handle("NEW 7 BUY LIMIT GTC 101 1"), (Lines{"REJECT 7 DUPLICATE_ID"}));
  EXPECT_TRUE(gw.book().empty());
}

TEST(Gateway, CancelUnknownOrFilledIdIsRejected) {
  Gateway gw;
  EXPECT_EQ(gw.handle("CANCEL 3"), (Lines{"REJECT 3 UNKNOWN_ID"}));
  gw.handle("NEW 1 SELL LIMIT GTC 100 1");
  gw.handle("NEW 2 BUY LIMIT GTC 100 1");
  EXPECT_EQ(gw.handle("CANCEL 1"), (Lines{"REJECT 1 UNKNOWN_ID"}));  // already fully filled
}

TEST(Gateway, ParseErrorsBecomeRejectsAndLeaveStateUnchanged) {
  Gateway gw;
  EXPECT_EQ(gw.handle("NEW 1 BUY LIMIT GTC 100 0"), (Lines{"REJECT 1 BAD_QUANTITY"}));
  EXPECT_EQ(gw.handle("garbage"), (Lines{"REJECT - UNKNOWN_COMMAND"}));
  EXPECT_TRUE(gw.book().empty());
  EXPECT_EQ(gw.handle("NEW 1 BUY LIMIT GTC 100 3"),
            (Lines{"ACK 1 RESTING 3"}));  // id 1 was never used
}

// ------------------------------------------------------------------ journal and replay

class JournalTest : public ::testing::Test {
protected:
  void SetUp() override {
    path_ =
        (std::filesystem::temp_directory_path() /
         ("lob_journal_" +
          std::string(::testing::UnitTest::GetInstance()->current_test_info()->name()) + ".log"))
            .string();
    std::filesystem::remove(path_);
  }
  void TearDown() override { std::filesystem::remove(path_); }

  std::string read_file() const {
    std::ifstream in(path_, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
  }

  std::string path_;
};

TEST_F(JournalTest, OnlyStateChangingCommandsAreJournaledInCanonicalForm) {
  {
    Gateway gw(std::make_unique<Journal>(path_));
    gw.handle("NEW   1 SELL LIMIT GTC 101 5");  // extra spaces normalized
    gw.handle("BOOK");                          // read-only
    gw.handle("NEW 1 SELL LIMIT GTC 101 5");    // duplicate: rejected
    gw.handle("CANCEL 99");                     // unknown: rejected
    gw.handle("NEW 2 BUY LIMIT GTC 0 5");       // bad price: rejected
    gw.handle("CANCEL 1");
  }
  EXPECT_EQ(read_file(), "NEW 1 SELL LIMIT GTC 101 5\nCANCEL 1\n");
}

TEST_F(JournalTest, ReplayRebuildsIdenticalStateAndKeepsDuplicateProtection) {
  const Lines session = {"NEW 1 SELL LIMIT GTC 101 5",
                         "NEW 2 SELL LIMIT GTC 103 4",
                         "NEW 3 BUY LIMIT GTC 99 2",
                         "NEW 4 BUY LIMIT IOC 101 3",
                         "CANCEL 3",
                         "NEW 5 SELL LIMIT GTC 103 1"};
  std::string before;
  {
    Gateway gw(std::make_unique<Journal>(path_));
    for (const auto& l : session) gw.handle(l);
    before = gw.book_line();
  }
  Gateway restarted;
  const auto stats = restarted.replay(path_);
  EXPECT_EQ(stats.commands, session.size());
  EXPECT_FALSE(stats.torn_tail);
  EXPECT_EQ(restarted.book_line(), before);
  EXPECT_EQ(restarted.book().quantity_at(lob::Side::Sell, 103), 5u);
  EXPECT_EQ(restarted.handle("NEW 4 BUY LIMIT GTC 90 1"), (Lines{"REJECT 4 DUPLICATE_ID"}));
  // Price-time priority survives too: order 2 (earlier) fills before order 5 at the same price.
  // Book now: ask 101x2 (order 1, after IOC 4 took 3), ask 103x4 (order 2) then 103x1 (order 5).
  EXPECT_EQ(restarted.handle("NEW 6 BUY LIMIT IOC 103 5"),
            (Lines{"FILL 6 1 101 2", "FILL 6 2 103 3", "ACK 6 FILLED"}));
  EXPECT_EQ(restarted.handle("NEW 7 BUY LIMIT IOC 103 5"),
            (Lines{"FILL 7 2 103 1", "FILL 7 5 103 1", "ACK 7 EXPIRED 3"}));
}

TEST_F(JournalTest, TornFinalLineIsDroppedAndTruncatedBeforeNewAppends) {
  {
    std::ofstream out(path_, std::ios::binary);
    out << "NEW 1 SELL LIMIT GTC 101 5\nNEW 2 SELL LIM";  // crash mid-write
  }
  Gateway gw;
  const auto stats = gw.replay(path_);
  EXPECT_EQ(stats.commands, 1u);
  EXPECT_TRUE(stats.torn_tail);
  gw.attach_journal(std::make_unique<Journal>(path_));
  gw.handle("NEW 2 SELL LIMIT GTC 102 1");  // id 2 was never acknowledged, so it is free
  EXPECT_EQ(read_file(), "NEW 1 SELL LIMIT GTC 101 5\nNEW 2 SELL LIMIT GTC 102 1\n");
}

TEST_F(JournalTest, MissingJournalMeansFreshStart) {
  Gateway gw;
  const auto stats = gw.replay(path_);
  EXPECT_EQ(stats.commands, 0u);
  EXPECT_TRUE(gw.book().empty());
}

TEST_F(JournalTest, CorruptJournalFailsLoudly) {
  {
    std::ofstream out(path_, std::ios::binary);
    out << "NEW 1 SELL LIMIT GTC 101 5\nNEW 1 SELL LIMIT GTC 101 5\n";  // impossible in a real
                                                                        // journal
  }
  Gateway gw;
  EXPECT_THROW(gw.replay(path_), std::runtime_error);
}

}  // namespace
