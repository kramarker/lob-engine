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
