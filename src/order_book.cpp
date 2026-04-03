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
    for (auto [ask_price, level] : asks_) {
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
    for (const auto& [bid_price, level] : bids_) {
      if (order.type != OrderType::Market && order.price > bid_price) {
        break;
      }
