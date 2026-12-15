#pragma once
#include "order.h"
#include <map>
#include <list>
#include <unordered_map>
#include <vector>
#include <cstddef>
#include <functional>
#include <unordered_set>
#include <optional>
#include <iostream>

struct Trade {
    uint64_t buy_order_id;
    uint64_t sell_order_id;
    double price;
    int quantity;
};

class OrderBook {
public:
    OrderBook() = default;
    // Deep copy rebuilds cancellation indexes: copying list iterators directly
    // would leave the copy pointing into the original price-level lists.
    OrderBook(const OrderBook& other);
    OrderBook& operator=(const OrderBook&) = delete;

    // Add a new limit order. Attempts to match it against the book first;
    // whatever quantity isn't filled gets rested in the book.
    // Returns the trades generated. Invalid or reused IDs throw std::invalid_argument.
    // Order IDs must remain unique even after an order is filled or cancelled.
    std::vector<Trade> addOrder(Order order);

    // Cancel a resting order by id. O(1) average case.
    bool cancelOrder(uint64_t order_id);

    // Decrease resting quantity without changing FIFO priority. Returns false
    // if the ID is absent or the requested quantity is not a strict reduction.
    bool reduceOrder(uint64_t order_id, int new_quantity);

    // Amend a resting order. Decreases at the same price keep FIFO priority;
    // price changes or size increases lose time priority and may execute.
    // Returns generated trades. Throws on invalid quantities/prices or absent ID.
    std::vector<Trade> amendOrder(uint64_t order_id, double new_price, int new_quantity);

    // Read-only views for market data and deterministic correctness tests.
    std::optional<double> bestBid() const;
    std::optional<double> bestAsk() const;
    std::vector<Order> restingOrders() const;
    // Average O(1) read-only lookup, avoiding full snapshots for command validation.
    std::optional<int> restingQuantity(uint64_t order_id) const {
        auto it = order_index_.find(order_id);
        if (it == order_index_.end()) return std::nullopt;
        return it->second.it->quantity;
    }

    void printBook() const;

    // Introspection helpers (used by the tests to check that empty price
    // levels are pruned and that the order index stays consistent).
    std::size_t bidLevelCount() const { return buy_levels_.size(); }
    std::size_t askLevelCount() const { return sell_levels_.size(); }
    std::size_t restingOrderCount() const { return order_index_.size(); }

private:
    // Buy side: highest price first  -> descending order
    // All matching and price-level ordering uses integer cents (tick size 0.01).
    std::map<int64_t, std::list<Order>, std::greater<int64_t>> buy_levels_;

    // Sell side: lowest price first -> ascending order (map's default)
    std::map<int64_t, std::list<Order>> sell_levels_;

    // Fast lookup for cancellation: order_id -> (side, price, iterator into the list)
    struct OrderLocation {
        Side side;
        int64_t price_ticks;
        std::list<Order>::iterator it;
    };
    std::unordered_map<uint64_t, OrderLocation> order_index_;

    // IDs are unique for the lifetime of the book, even after fill or cancel.
    std::unordered_set<uint64_t> seen_order_ids_;

    std::vector<Trade> routeValidatedOrder(Order incoming, int64_t price_ticks);
    std::vector<Trade> matchBuy(Order& incoming);
    std::vector<Trade> matchSell(Order& incoming);
};
