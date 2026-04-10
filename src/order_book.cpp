#include "lob/order_book.hpp"

#include <cassert>

namespace lob {

template <class OppositeMap, class Crosses>
void OrderBook::match(Order& order,
                      OppositeMap& opposite,
                      const Crosses& crosses,
                      std::vector<Fill>& fills) {
  // Walk the opposite side best-price-first. begin() is the best level by the
  // map's comparator, and within a level the deque front is the oldest resting
  // order, so consuming front-to-back honours price-time priority on both axes.
  while (order.quantity > 0 && !opposite.empty()) {
    const auto best = opposite.begin();
    const Price level_price = best->first;
    if (!crosses(level_price)) {
      break;  // best opposite price is beyond our limit: no longer crossing.
    }
    Level& level = best->second;

    // Consume resting orders this incoming order can fully absorb.
    while (!level.empty() && order.quantity >= level.front().quantity) {
      const RestingOrder& maker = level.front();
      fills.push_back({order.id, maker.id, level_price, maker.quantity});
      order.quantity -= maker.quantity;
      index_.erase(maker.id);
      level.pop_front();
    }

    if (level.empty()) {
      opposite.erase(best);
    } else if (order.quantity > 0) {
      // The incoming order is smaller than the oldest resting order left at this
      // price: fill it fully and decrement the maker in place. The maker keeps
      // its place at the front of the level, so its index entry is untouched.
      RestingOrder& maker = level.front();
      fills.push_back({order.id, maker.id, level_price, order.quantity});
      maker.quantity -= order.quantity;
      order.quantity = 0;
    }
  }
}

Quantity OrderBook::fillable_quantity(const Order& order) const {
  // Sum the quantity reachable while still crossing, short-circuiting as soon as
  // the order's full size is covered. Read-only: this runs before a fill-or-kill
  // commits, so it must not mutate the book.
  Quantity available = 0;
  if (is_buy(order.side)) {
    for (const auto& [ask_price, level] : asks_) {
      if (order.type != OrderType::Market && order.price < ask_price) {
        break;
      }
      for (const RestingOrder& maker : level) {
        available += maker.quantity;
        if (available >= order.quantity) {
          return order.quantity;
        }
      }
    }
  } else {
    for (auto [bid_price, level] : bids_) {
      if (order.type != OrderType::Market && order.price > bid_price) {
        break;
      }
      for (const RestingOrder& maker : level) {
        available += maker.quantity;
        if (available >= order.quantity) {
          return order.quantity;
        }
      }
    }
  }
  return available;
}

std::vector<Fill> OrderBook::submit(const Order& incoming) {
  std::vector<Fill> fills;
  Order order = incoming;  // working copy; quantity is decremented as it fills.

  // Fill-or-kill is decided up front: if the book cannot fill the whole order,
  // reject it without touching any state, so a partial sweep is never left
  // behind. This costs one read-only pass but keeps the commit atomic.
  if (order.tif == TimeInForce::FOK && fillable_quantity(order) < order.quantity) {
    return fills;
  }

  if (is_buy(order.side)) {
    const auto crosses = [&](Price ask_price) {
      return order.type == OrderType::Market || order.price >= ask_price;
    };
    match(order, asks_, crosses, fills);
  } else {
    const auto crosses = [&](Price bid_price) {
      return order.type == OrderType::Market || order.price <= bid_price;
    };
    match(order, bids_, crosses, fills);
  }

  // Only a GTC limit order rests its remainder; market, IOC and FOK orders
  // never rest. (A FOK that reached here filled in full, so its remainder is
  // already zero, but the type/tif guard makes the intent explicit.)
  const bool rests =
      order.type == OrderType::Limit && order.tif == TimeInForce::GTC && order.quantity > 0;
  if (rests) {
    // Price-time priority is maintained on two axes: across price levels by the
    // maps' key ordering (best price is always begin()), and within a level by
    // appending to the back so earlier arrivals — carrying a lower sequence —
    // stay at the front where matching consumes them first. The assertion pins
    // that within-level invariant.
    const RestingOrder resting{order.id, order.quantity, next_seq_++};
    Level& level = is_buy(order.side) ? bids_[order.price] : asks_[order.price];
    assert((level.empty() || level.back().seq < resting.seq) &&
           "price-time priority: a later arrival must rest behind earlier ones");
    level.push_back(resting);
    index_.emplace(order.id, Locator{order.side, order.price});
  }

  return fills;
}

bool OrderBook::cancel(OrderId id) {
  const auto it = index_.find(id);
  if (it == index_.end()) {
    return false;  // unknown id, or one that already fully traded.
  }
  const Locator loc = it->second;
  index_.erase(it);

  // The index gives the level in O(1); finding the order within the level is a
  // linear scan, since a deque is not addressable by id. This is the baseline's
  // structural cost — the flat implementation will make cancel O(1) with
