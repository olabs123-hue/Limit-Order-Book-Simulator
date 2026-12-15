#include "order_book.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <cstdint>
#include <limits>

namespace {
constexpr double kTickScale = 100.0;
constexpr double kMaxExactTicks = 9007199254740991.0; // 2^53 - 1

int64_t toTicks(double price) {
    if (!std::isfinite(price) || price <= 0.0 || price * kTickScale > kMaxExactTicks) {
        throw std::invalid_argument("price outside supported positive tick range");
    }
    const double scaled = price * kTickScale;
    const double nearest = std::round(scaled);
    // Allow normal binary floating-point rounding but reject fractional ticks.
    if (std::fabs(scaled - nearest) > 1e-7) {
        throw std::invalid_argument("price must be a multiple of 0.01");
    }
    return static_cast<int64_t>(nearest);
}

double fromTicks(int64_t ticks) { return static_cast<double>(ticks) / kTickScale; }
} // namespace

OrderBook::OrderBook(const OrderBook& other)
    : buy_levels_(other.buy_levels_),
      sell_levels_(other.sell_levels_),
      seen_order_ids_(other.seen_order_ids_) {
    order_index_.reserve(other.order_index_.size());
    for (auto& level : buy_levels_) {
        for (auto it = level.second.begin(); it != level.second.end(); ++it) {
            order_index_.emplace(it->id, OrderLocation{Side::BUY, level.first, it});
        }
    }
    for (auto& level : sell_levels_) {
        for (auto it = level.second.begin(); it != level.second.end(); ++it) {
            order_index_.emplace(it->id, OrderLocation{Side::SELL, level.first, it});
        }
    }
}

std::vector<Trade> OrderBook::addOrder(Order order) {
    // Validate before any matching or mutation: malformed orders must not
    // alter resting liquidity or create an inconsistent cancellation index.
    if (order.side != Side::BUY && order.side != Side::SELL) {
        throw std::invalid_argument("invalid order side");
    }
    const int64_t price_ticks = toTicks(order.price);
    order.price = fromTicks(price_ticks); // canonical API representation
    if (order.quantity <= 0) {
        throw std::invalid_argument("quantity must be positive");
    }
    if (!seen_order_ids_.insert(order.id).second) {
        throw std::invalid_argument("order ID already used");
    }

    return routeValidatedOrder(order, price_ticks);
}

std::vector<Trade> OrderBook::routeValidatedOrder(Order order, int64_t price_ticks) {
    std::vector<Trade> trades;

    if (order.side == Side::BUY) {
        trades = matchBuy(order);
    } else {
        trades = matchSell(order);
    }

    // If quantity remains after matching, rest the order in the book.
    if (order.quantity > 0) {
        if (order.side == Side::BUY) {
            auto& dq = buy_levels_[price_ticks];
            dq.push_back(order);
            auto it = std::prev(dq.end());
            order_index_[order.id] = {Side::BUY, price_ticks, it};
        } else {
            auto& dq = sell_levels_[price_ticks];
            dq.push_back(order);
            auto it = std::prev(dq.end());
            order_index_[order.id] = {Side::SELL, price_ticks, it};
        }
    }

    return trades;
}

std::vector<Trade> OrderBook::matchBuy(Order& incoming) {
    std::vector<Trade> trades;

    // Walk the sell side from lowest price upward, while incoming buy
    // price is >= the best ask (i.e. a match is possible), and while
    // the incoming order still has quantity left to fill.
    const int64_t incoming_ticks = toTicks(incoming.price);
    auto level_it = sell_levels_.begin();
    while (incoming.quantity > 0 && level_it != sell_levels_.end()
           && incoming_ticks >= level_it->first) {

        auto& orders_at_level = level_it->second;

        while (incoming.quantity > 0 && !orders_at_level.empty()) {
            Order& resting = orders_at_level.front();
            int fill_qty = std::min(incoming.quantity, resting.quantity);

            trades.push_back({incoming.id, resting.id, resting.price, fill_qty});

            incoming.quantity -= fill_qty;
            resting.quantity -= fill_qty;

            if (resting.quantity == 0) {
                order_index_.erase(resting.id);
                orders_at_level.pop_front();
            }
        }

        if (orders_at_level.empty()) {
            level_it = sell_levels_.erase(level_it); // remove empty price level
        } else {
            ++level_it;
        }
    }

    return trades;
}

std::vector<Trade> OrderBook::matchSell(Order& incoming) {
    std::vector<Trade> trades;

    const int64_t incoming_ticks = toTicks(incoming.price);
    auto level_it = buy_levels_.begin();
    while (incoming.quantity > 0 && level_it != buy_levels_.end()
           && incoming_ticks <= level_it->first) {

        auto& orders_at_level = level_it->second;

        while (incoming.quantity > 0 && !orders_at_level.empty()) {
            Order& resting = orders_at_level.front();
            int fill_qty = std::min(incoming.quantity, resting.quantity);

            trades.push_back({resting.id, incoming.id, resting.price, fill_qty});

            incoming.quantity -= fill_qty;
            resting.quantity -= fill_qty;

            if (resting.quantity == 0) {
                order_index_.erase(resting.id);
                orders_at_level.pop_front();
            }
        }

        if (orders_at_level.empty()) {
            level_it = buy_levels_.erase(level_it);
        } else {
            ++level_it;
        }
    }

    return trades;
}

bool OrderBook::cancelOrder(uint64_t order_id) {
    auto found = order_index_.find(order_id);
    if (found == order_index_.end()) {
        return false; // order not found (already filled or never existed)
    }

    const OrderLocation& loc = found->second;

    if (loc.side == Side::BUY) {
        auto level_it = buy_levels_.find(loc.price_ticks);
        level_it->second.erase(loc.it);
        if (level_it->second.empty()) {
            buy_levels_.erase(level_it);
        }
    } else {
        auto level_it = sell_levels_.find(loc.price_ticks);
        level_it->second.erase(loc.it);
        if (level_it->second.empty()) {
            sell_levels_.erase(level_it);
        }
    }

    order_index_.erase(found);
    return true;
}

void OrderBook::printBook() const {
    std::cout << "----- SELL (asks) -----\n";
    for (auto it = sell_levels_.rbegin(); it != sell_levels_.rend(); ++it) {
        int total = 0;
        for (auto& o : it->second) total += o.quantity;
        std::cout << "  " << fromTicks(it->first) << " x " << total << "\n";
    }
    std::cout << "----- BUY (bids) -----\n";
    for (auto& [price, orders] : buy_levels_) {
        int total = 0;
        for (auto& o : orders) total += o.quantity;
        std::cout << "  " << fromTicks(price) << " x " << total << "\n";
    }
    std::cout << "------------------------\n";
}

// A quantity reduction does not alter price-time priority. A size increase
// would require a new queue position and is intentionally not supported.
std::vector<Trade> OrderBook::amendOrder(uint64_t order_id, double new_price, int new_quantity) {
    // Validate before changing the resting book, including tick-grid checks.
    const int64_t new_ticks = toTicks(new_price);
    if (new_quantity <= 0) throw std::invalid_argument("quantity must be positive");
    const auto found = order_index_.find(order_id);
    if (found == order_index_.end()) throw std::invalid_argument("order is not resting");
    const Order current = *found->second.it;
    if (new_ticks == found->second.price_ticks && new_quantity <= current.quantity) {
        found->second.it->quantity = new_quantity;
        return {}; // same price, non-increase: retain position
    }
    // Re-prioritize increases/price changes: remove old resting order, then
    // run the replacement through regular crossing and FIFO insertion.
    // This is a single-threaded prototype; allocator exceptions during
    // matching do not provide rollback/strong exception guarantees.
    cancelOrder(order_id);
    Order updated{order_id, current.side, fromTicks(new_ticks), new_quantity, current.timestamp};
    return routeValidatedOrder(updated, new_ticks);
}

bool OrderBook::reduceOrder(uint64_t order_id, int new_quantity) {
    auto it = order_index_.find(order_id);
    if (it == order_index_.end() || new_quantity <= 0 || new_quantity >= it->second.it->quantity) {
        return false;
    }
    it->second.it->quantity = new_quantity;
    return true;
}

std::optional<double> OrderBook::bestBid() const {
    if (buy_levels_.empty()) return std::nullopt;
    return fromTicks(buy_levels_.begin()->first);
}

std::optional<double> OrderBook::bestAsk() const {
    if (sell_levels_.empty()) return std::nullopt;
    return fromTicks(sell_levels_.begin()->first);
}

std::vector<Order> OrderBook::restingOrders() const {
    std::vector<Order> result;
    result.reserve(order_index_.size());
    for (const auto& [price, queue] : buy_levels_) {
        for (const auto& order : queue) result.push_back(order);
    }
    for (const auto& [price, queue] : sell_levels_) {
        for (const auto& order : queue) result.push_back(order);
    }
    return result;
}
