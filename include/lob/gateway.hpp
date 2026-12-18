#pragma once

#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

#include "lob/order_book.hpp"
#include "lob/protocol.hpp"

// Order-entry gateway: validates text commands, applies them to an OrderBook, and reports the
// outcome.
//
// Responses (one or more lines per command):
//   FILL <taker> <maker> <price> <qty>      one per execution, in execution order
//   ACK <id> RESTING <qty>                  GTC limit remainder now rests in the book
//   ACK <id> FILLED                         fully executed
//   ACK <id> EXPIRED <qty>                  IOC or market remainder discarded (qty = unfilled part)
//   ACK <id> KILLED <qty>                   fill-or-kill could not fill completely; nothing traded
//   CANCELED <id>
//   REJECT <id|-> <REASON>                  see RejectReason; state is unchanged
//   BOOK bid=<px>x<qty>|- ask=<px>x<qty>|- orders=<n>
//
// Persistence: with a journal attached, every command that changes state (an accepted NEW or a
// successful CANCEL) is appended and flushed BEFORE its response is produced (write-ahead).
// Restarting with the same journal replays those commands through the same code path, and because
// matching is deterministic the rebuilt book is identical.

namespace lob {

class Journal {
public:
  // Opens (creating if needed) `path` for appending.
  explicit Journal(const std::string& path);
  ~Journal();
  Journal(const Journal&) = delete;
  Journal& operator=(const Journal&) = delete;

  void append(std::string_view line);  // writes line + '\n' and flushes to the OS

  // Reads the complete lines of an existing journal. A final line without '\n' is a write torn by a
  // crash; it is not returned, `torn_tail` is set, and `valid_bytes` is the length up to the last
  // '\n'. The command on a torn line was never acknowledged, so dropping it is correct.
  static std::vector<std::string> read_lines(const std::string& path,
                                             bool& torn_tail,
                                             std::uintmax_t& valid_bytes);

private:
  std::FILE* file_{nullptr};
};

struct ReplayStats {
  std::size_t commands{0};
  bool torn_tail{false};
};

class Gateway {
public:
  Gateway() = default;
  explicit Gateway(std::unique_ptr<Journal> journal) : journal_(std::move(journal)) {}

  // Handles one input line and returns the response lines (empty for blank/comment lines).
  std::vector<std::string> handle(std::string_view line);

  // Rebuilds state from an existing journal (no output, nothing re-journaled) and truncates a torn
  // final line so later appends start on a clean line. Call before attach_journal. Throws
  // std::runtime_error if a journaled command is rejected on replay (the journal was edited or
  // comes from another version).
  ReplayStats replay(const std::string& journal_path);

  // Starts write-ahead journaling of accepted commands.
  void attach_journal(std::unique_ptr<Journal> journal) { journal_ = std::move(journal); }

  const OrderBook& book() const noexcept { return book_; }
  std::string book_line() const;

private:
  std::vector<std::string> apply(const ParseResult& cmd, bool journal_it);

  OrderBook book_;
  std::unordered_set<OrderId>
      used_ids_;  // every ID ever accepted this session (IDs are never reused)
  std::unique_ptr<Journal> journal_;
};

}  // namespace lob
