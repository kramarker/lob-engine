# Order-entry gateway

`lob_gateway` puts the matching core behind an interface a client could actually use. It checks every request, applies it to the book, reports what happened, and keeps a write-ahead journal so the book survives a restart.

```
stdin ──► parse_command ──► Gateway::apply ─┬─► validate (dup ID? unknown cancel?) ──► REJECT
          (syntax only)                     │
                                            ├─► journal.append + fflush   (write-ahead)
                                            ├─► OrderBook::submit / cancel
                                            └─► FILL… / ACK / CANCELED ──► stdout
```

| File | Role |
|---|---|
| `include/lob/protocol.hpp`, `src/protocol.cpp` | Parse one line into a typed command, or a `ParseError` with a reason. Canonical formatting of commands for the journal. |
| `include/lob/gateway.hpp`, `src/gateway.cpp` | Stateful validation, applying commands to `OrderBook`, response formatting, `Journal`, replay. |
| `tools/lob_gateway.cpp` | CLI: replay the journal if one is given, then run a stdin→stdout loop. |
| `tests/test_gateway.cpp` | 14 tests: parsing, responses, journal contents, replay, recovery. |
| `examples/session.txt`, `.expected` | Example input and its exact expected output. ctest compares them. |

## Protocol

```
NEW <id> <BUY|SELL> <LIMIT|MARKET> <GTC|IOC|FOK> <price> <qty>
CANCEL <id>
BOOK
```

- One command per line.
- Blank lines and lines starting with `#` are ignored.
- IDs and quantities are unsigned 64-bit integers. Prices are signed 64-bit ticks.
- A market order still carries a price field (use `0`); the engine ignores it.

| Response | Meaning |
|---|---|
| `FILL <taker> <maker> <price> <qty>` | One execution, at the maker's price. A command can produce several, in execution order. |
| `ACK <id> RESTING <qty>` | The GTC limit remainder is in the book. |
| `ACK <id> FILLED` | Fully executed. |
| `ACK <id> EXPIRED <qty>` | IOC or market order: the unfilled remainder was discarded. |
| `ACK <id> KILLED <qty>` | FOK could not fill completely, so nothing traded. |
| `CANCELED <id>` | Removed from the book. |
| `REJECT <id or -> <REASON>` | Nothing changed. Reasons: `UNKNOWN_COMMAND`, `WRONG_FIELD_COUNT`, `BAD_ID`, `BAD_SIDE`, `BAD_TYPE`, `BAD_TIF`, `BAD_PRICE`, `BAD_QUANTITY`, `MARKET_GTC`, `DUPLICATE_ID`, `UNKNOWN_ID`. |
| `BOOK bid=<px>x<qty> ask=<px>x<qty> orders=<n>` | Top of book (`-` = empty side) and the resting order count. |

Example session (this is `examples/session.txt`, abridged):

```
> NEW 1 SELL LIMIT GTC 101 5        ACK 1 RESTING 5
> NEW 2 SELL LIMIT GTC 102 5        ACK 2 RESTING 5
> NEW 3 BUY LIMIT GTC 102 7         FILL 3 1 101 5
                                    FILL 3 2 102 2
                                    ACK 3 FILLED
> NEW 3 BUY LIMIT GTC 99 1          REJECT 3 DUPLICATE_ID
> NEW 6 BUY LIMIT FOK 102 9         ACK 6 KILLED 9
> NEW 7 BUY LIMIT IOC 102 4         FILL 7 2 102 3
                                    ACK 7 EXPIRED 1
```

## Design decisions

**Parsing is separate from validation.**
- `parse_command` is a pure function of one line. It checks shape, keywords and number ranges, which makes it trivial to unit-test.
- Rules that need state (has this ID been used? is it resting?) live in `Gateway`.
- This split also keeps replay honest: journaled lines go through exactly the same parser and validator as live input.

**IDs are never reused within a session.**
- Without this check, reusing the ID of a resting order corrupts the core's `id → location` index (see the README's Known limitations).
- The gateway refuses any ID it has ever accepted, not just IDs that are currently resting. A client that reuses an ID after a fill almost certainly has a bug, and silently accepting it would make fills hard to reconcile.
- The cost is one `unordered_set` entry per order.

**Write-ahead journaling.**
- For `NEW`, the canonical command is appended and flushed before `submit` runs, so no client ever sees a fill that the journal doesn't contain.
- `CANCEL` is journaled right after it succeeds, because the core has no "is this resting?" query. That is still safe: a crash between the two loses a cancel that was never acknowledged.
- Only state-changing commands are journaled. Rejected lines, `BOOK` queries and comments are not, so the journal is the minimal history that reproduces the book.

**Replay is the recovery mechanism, which requires determinism.**
- The book is a pure function of the ordered command history. Nothing time-based or random influences matching; sequence numbers come from submission order.
- Replaying the journal therefore reconstructs identical state, including FIFO priority within price levels. A test checks this by comparing the book and subsequent fills before and after a restart.
- If a journaled command is rejected on replay, the journal was edited or was written by an incompatible version. Replay throws rather than silently building a different book.

**Torn writes.**
- If the process dies mid-append, the journal ends without `\n`. That command was never acknowledged, so replay drops it and truncates the file to the last complete line before new appends.
- Without the truncation, the next command would be glued onto the fragment and corrupt the journal on the following restart. A test covers this case.

**Durability level.** `fflush` hands the data to the OS on every write, which survives a crash of this process but not a power failure. `fsync` per command would close that gap at a cost of roughly milliseconds per write on typical disks. Real systems amortize that cost by batching: group commit, where one `fsync` covers several commands.

## Not built yet (good next steps)

1. **TCP transport.**
   - Accept connections and feed each line to `Gateway::handle`.
   - The protocol is already line-based, so this is a transport change only.
   - Decide how to tag responses with a client/session ID, and what happens to a client's resting orders when it disconnects.
2. **Snapshots and compaction.**
   - Periodically write the resting book and the used-ID set, then truncate the journal.
   - Recovery becomes "load snapshot, then replay the tail".
3. **Group-commit `fsync`.**
   - Measure p50/p99 per-command latency with `fflush` only, with `fsync` per command, and with `fsync` every N commands or every 1 ms.
4. **Fix duplicate-ID handling in the core**, so library users get the same protection the gateway provides.
