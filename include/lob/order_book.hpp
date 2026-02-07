#pragma once

#include <cstddef>
#include <deque>
#include <functional>
#include <map>
#include <optional>
#include <unordered_map>
#include <vector>

#include "lob/order.hpp"
#include "lob/side.hpp"
#include "lob/types.hpp"

namespace lob {

// A price-time-priority limit order book.
//
// This is the correctness-first baseline implementation: each side is a
// std::map of price levels, and each level is a FIFO queue of resting orders.
// (A cache-optimized rewrite over a flat structure comes later; the public
// interface here is what that rewrite will have to match.)
//
// Cancellation is supported via an id -> location index. In this map-of-deques
// layout a cancel still costs a linear scan of the target price level (the
// deque is not addressable by id), which is the baseline's main structural
// weakness; the flat implementation will remove it with intrusive links.
class OrderBook {
public:
  // Submits an order. The order crosses the opposite side wherever its price
  // and type allow (honouring price-time priority), producing zero or more
  // fills; any remainder rests only for a GTC limit order. Returns the fills
  // generated, in execution order.
  //
  // Semantics by type / time-in-force:
  //   - Limit + GTC: cross, then rest any remainder.
  //   - Limit + IOC: cross, then discard any remainder.
  //   - Limit + FOK: cross only if the order can be filled in full; otherwise
  //     no fills are produced and the book is left unchanged.
  //   - Market: cross against all reachable levels regardless of price; never
  //     rests. A market FOK is rejected unless the whole size can be filled.
  std::vector<Fill> submit(const Order& order);

  // Cancels a resting order by id. Returns true if an order with that id was
  // resting and has been removed, false otherwise (unknown id, or an id that
  // already fully traded). Idempotent: cancelling an absent id is a no-op.
  bool cancel(OrderId id);

  // Best resting prices, or std::nullopt when that side is empty.
  std::optional<Price> best_bid() const;
  std::optional<Price> best_ask() const;

