#include "order_book.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <cmath>
#include <algorithm>
#include <limits>
#include <stdexcept>
#include <random>
#include <unordered_map>
#include <vector>

namespace {

Order makeOrder(uint64_t id, Side side, double price, int qty) {
    return Order{id, side, price, qty, id};  // timestamp == id keeps arrival order obvious
}

int totalQty(const std::vector<Trade>& trades) {
    int sum = 0;
    for (const auto& t : trades) sum += t.quantity;
    return sum;
}

}  // namespace

// ---------------------------------------------------------------- basic matching

TEST(OrderBookMatching, NonCrossingOrdersDoNotTrade) {
    OrderBook book;
    EXPECT_TRUE(book.addOrder(makeOrder(1, Side::BUY, 99.0, 10)).empty());
    EXPECT_TRUE(book.addOrder(makeOrder(2, Side::SELL, 100.0, 10)).empty());
}

TEST(OrderBookMatching, CrossingOrderTradesAtRestingPrice) {
    OrderBook book;
    book.addOrder(makeOrder(1, Side::SELL, 100.0, 10));

    // Buyer is willing to pay 101, but the trade happens at the resting price.
    auto trades = book.addOrder(makeOrder(2, Side::BUY, 101.0, 10));

    ASSERT_EQ(trades.size(), 1u);
    EXPECT_EQ(trades[0].buy_order_id, 2u);
    EXPECT_EQ(trades[0].sell_order_id, 1u);
    EXPECT_DOUBLE_EQ(trades[0].price, 100.0);
    EXPECT_EQ(trades[0].quantity, 10);
}

TEST(OrderBookMatching, SellSideTradesAtRestingBidPrice) {
    OrderBook book;
    book.addOrder(makeOrder(1, Side::BUY, 100.0, 10));

    auto trades = book.addOrder(makeOrder(2, Side::SELL, 99.0, 10));

    ASSERT_EQ(trades.size(), 1u);
    EXPECT_EQ(trades[0].buy_order_id, 1u);
    EXPECT_EQ(trades[0].sell_order_id, 2u);
    EXPECT_DOUBLE_EQ(trades[0].price, 100.0);
}

TEST(OrderBookMatching, EqualPricesCross) {
    OrderBook book;
    book.addOrder(makeOrder(1, Side::SELL, 100.0, 5));
    auto trades = book.addOrder(makeOrder(2, Side::BUY, 100.0, 5));
    ASSERT_EQ(trades.size(), 1u);
    EXPECT_EQ(trades[0].quantity, 5);
}

// ---------------------------------------------------------------- partial fills

TEST(OrderBookPartialFills, IncomingLargerThanRestingRestsTheRemainder) {
    OrderBook book;
    book.addOrder(makeOrder(1, Side::SELL, 100.0, 10));

    auto first = book.addOrder(makeOrder(2, Side::BUY, 101.0, 25));
    ASSERT_EQ(first.size(), 1u);
    EXPECT_EQ(first[0].quantity, 10);

    // The remaining 15 should now rest as a bid at 101 and match a later seller
    // at the resting (bid) price.
    auto second = book.addOrder(makeOrder(3, Side::SELL, 100.0, 15));
    ASSERT_EQ(second.size(), 1u);
    EXPECT_EQ(second[0].buy_order_id, 2u);
    EXPECT_EQ(second[0].sell_order_id, 3u);
    EXPECT_EQ(second[0].quantity, 15);
    EXPECT_DOUBLE_EQ(second[0].price, 101.0);
}

TEST(OrderBookPartialFills, RestingLargerThanIncomingKeepsTheRemainder) {
    OrderBook book;
    book.addOrder(makeOrder(1, Side::SELL, 100.0, 50));

    auto a = book.addOrder(makeOrder(2, Side::BUY, 100.0, 20));
    auto b = book.addOrder(makeOrder(3, Side::BUY, 100.0, 30));
    auto c = book.addOrder(makeOrder(4, Side::BUY, 100.0, 1));  // nothing left to hit

    ASSERT_EQ(a.size(), 1u);
    EXPECT_EQ(a[0].quantity, 20);
    ASSERT_EQ(b.size(), 1u);
    EXPECT_EQ(b[0].quantity, 30);
    EXPECT_TRUE(c.empty());
}

// ---------------------------------------------------------------- priority rules

TEST(OrderBookPriority, BestPriceIsMatchedFirstAcrossLevels) {
    OrderBook book;
    book.addOrder(makeOrder(1, Side::SELL, 102.0, 10));
    book.addOrder(makeOrder(2, Side::SELL, 100.0, 10));
    book.addOrder(makeOrder(3, Side::SELL, 101.0, 10));

    auto trades = book.addOrder(makeOrder(4, Side::BUY, 102.0, 30));

    ASSERT_EQ(trades.size(), 3u);
    EXPECT_EQ(trades[0].sell_order_id, 2u);  // 100
    EXPECT_EQ(trades[1].sell_order_id, 3u);  // 101
    EXPECT_EQ(trades[2].sell_order_id, 1u);  // 102
    EXPECT_DOUBLE_EQ(trades[0].price, 100.0);
    EXPECT_DOUBLE_EQ(trades[1].price, 101.0);
    EXPECT_DOUBLE_EQ(trades[2].price, 102.0);
}

TEST(OrderBookPriority, HighestBidIsMatchedFirst) {
    OrderBook book;
    book.addOrder(makeOrder(1, Side::BUY, 98.0, 10));
    book.addOrder(makeOrder(2, Side::BUY, 100.0, 10));
    book.addOrder(makeOrder(3, Side::BUY, 99.0, 10));

    auto trades = book.addOrder(makeOrder(4, Side::SELL, 98.0, 30));

    ASSERT_EQ(trades.size(), 3u);
    EXPECT_EQ(trades[0].buy_order_id, 2u);  // 100
    EXPECT_EQ(trades[1].buy_order_id, 3u);  // 99
    EXPECT_EQ(trades[2].buy_order_id, 1u);  // 98
}

TEST(OrderBookPriority, SamePriceIsFirstInFirstOut) {
    OrderBook book;
    book.addOrder(makeOrder(1, Side::SELL, 100.0, 5));
    book.addOrder(makeOrder(2, Side::SELL, 100.0, 5));
    book.addOrder(makeOrder(3, Side::SELL, 100.0, 5));

    auto trades = book.addOrder(makeOrder(4, Side::BUY, 100.0, 12));

    ASSERT_EQ(trades.size(), 3u);
    EXPECT_EQ(trades[0].sell_order_id, 1u);
    EXPECT_EQ(trades[1].sell_order_id, 2u);
    EXPECT_EQ(trades[2].sell_order_id, 3u);
    EXPECT_EQ(trades[2].quantity, 2);  // last order only partially consumed
}

TEST(OrderBookPriority, PartiallyFilledOrderKeepsItsQueuePosition) {
    OrderBook book;
    book.addOrder(makeOrder(1, Side::SELL, 100.0, 10));
    book.addOrder(makeOrder(2, Side::SELL, 100.0, 10));

    book.addOrder(makeOrder(3, Side::BUY, 100.0, 4));   // partially fills order 1
    auto trades = book.addOrder(makeOrder(4, Side::BUY, 100.0, 8));

    ASSERT_EQ(trades.size(), 2u);
    EXPECT_EQ(trades[0].sell_order_id, 1u);  // still first in line
    EXPECT_EQ(trades[0].quantity, 6);
    EXPECT_EQ(trades[1].sell_order_id, 2u);
    EXPECT_EQ(trades[1].quantity, 2);
}

// ---------------------------------------------------------------- cancellation

TEST(OrderBookCancel, CancelRestingOrderSucceedsOnceThenFails) {
    OrderBook book;
    book.addOrder(makeOrder(1, Side::SELL, 100.0, 10));

    EXPECT_TRUE(book.cancelOrder(1));
    EXPECT_FALSE(book.cancelOrder(1));
}

TEST(OrderBookCancel, CancelUnknownIdFails) {
    OrderBook book;
    EXPECT_FALSE(book.cancelOrder(12345));
}

TEST(OrderBookCancel, CancelledOrderCannotBeMatched) {
    OrderBook book;
    book.addOrder(makeOrder(1, Side::SELL, 100.0, 10));
    ASSERT_TRUE(book.cancelOrder(1));

    EXPECT_TRUE(book.addOrder(makeOrder(2, Side::BUY, 100.0, 10)).empty());
}

TEST(OrderBookCancel, FullyFilledOrderCannotBeCancelled) {
    OrderBook book;
    book.addOrder(makeOrder(1, Side::SELL, 100.0, 10));
    book.addOrder(makeOrder(2, Side::BUY, 100.0, 10));

    EXPECT_FALSE(book.cancelOrder(1));
    EXPECT_FALSE(book.cancelOrder(2));
}

TEST(OrderBookCancel, CancellingOneOrderLeavesOthersAtTheLevelIntact) {
    OrderBook book;
    book.addOrder(makeOrder(1, Side::SELL, 100.0, 5));
    book.addOrder(makeOrder(2, Side::SELL, 100.0, 5));
    book.addOrder(makeOrder(3, Side::SELL, 100.0, 5));
    ASSERT_TRUE(book.cancelOrder(2));

    auto trades = book.addOrder(makeOrder(4, Side::BUY, 100.0, 10));

    ASSERT_EQ(trades.size(), 2u);
    EXPECT_EQ(trades[0].sell_order_id, 1u);
    EXPECT_EQ(trades[1].sell_order_id, 3u);
}

TEST(OrderBookCancel, EmptiedLevelDoesNotLeaveAStaleBestPrice) {
    OrderBook book;
    book.addOrder(makeOrder(1, Side::SELL, 100.0, 10));
    book.addOrder(makeOrder(2, Side::SELL, 101.0, 10));
    ASSERT_TRUE(book.cancelOrder(1));  // level 100 is now empty and must be pruned

    auto trades = book.addOrder(makeOrder(3, Side::BUY, 101.0, 10));

    ASSERT_EQ(trades.size(), 1u);
    EXPECT_EQ(trades[0].sell_order_id, 2u);
    EXPECT_DOUBLE_EQ(trades[0].price, 101.0);
}

TEST(OrderBookCancel, PartiallyFilledRestingOrderCanBeCancelled) {
    OrderBook book;
    book.addOrder(makeOrder(1, Side::SELL, 100.0, 10));
    book.addOrder(makeOrder(2, Side::BUY, 100.0, 4));

    EXPECT_TRUE(book.cancelOrder(1));
    EXPECT_TRUE(book.addOrder(makeOrder(3, Side::BUY, 100.0, 6)).empty());
}

// ---------------------------------------------------------------- bookkeeping

TEST(OrderBookBookkeeping, EmptyPriceLevelsArePrunedOnCancel) {
    OrderBook book;
    book.addOrder(makeOrder(1, Side::SELL, 100.0, 5));
    book.addOrder(makeOrder(2, Side::SELL, 100.0, 5));
    book.addOrder(makeOrder(3, Side::SELL, 101.0, 5));
    ASSERT_EQ(book.askLevelCount(), 2u);

    book.cancelOrder(1);
    EXPECT_EQ(book.askLevelCount(), 2u);  // level 100 still holds order 2
    book.cancelOrder(2);
    EXPECT_EQ(book.askLevelCount(), 1u);  // level 100 is now gone
    book.cancelOrder(3);
    EXPECT_EQ(book.askLevelCount(), 0u);
    EXPECT_EQ(book.restingOrderCount(), 0u);
}

TEST(OrderBookBookkeeping, EmptyPriceLevelsArePrunedAfterFills) {
    OrderBook book;
    book.addOrder(makeOrder(1, Side::BUY, 99.0, 5));
    book.addOrder(makeOrder(2, Side::BUY, 98.0, 5));
    ASSERT_EQ(book.bidLevelCount(), 2u);

    book.addOrder(makeOrder(3, Side::SELL, 98.0, 10));  // sweeps both bid levels

    EXPECT_EQ(book.bidLevelCount(), 0u);
    EXPECT_EQ(book.askLevelCount(), 0u);
    EXPECT_EQ(book.restingOrderCount(), 0u);
}

TEST(OrderBookBookkeeping, OrderIndexTracksOnlyRestingOrders) {
    OrderBook book;
    book.addOrder(makeOrder(1, Side::SELL, 100.0, 10));
    EXPECT_EQ(book.restingOrderCount(), 1u);

    book.addOrder(makeOrder(2, Side::BUY, 100.0, 4));  // partial fill: order 1 still rests
    EXPECT_EQ(book.restingOrderCount(), 1u);

    book.addOrder(makeOrder(3, Side::BUY, 100.0, 6));  // finishes order 1; nothing left to rest
    EXPECT_EQ(book.restingOrderCount(), 0u);
}

// ---------------------------------------------------------------- invariants

// Randomised check against an independent record of each order's limit price
// and quantity. Fixed seed so failures are reproducible.
TEST(OrderBookInvariants, RandomFlowRespectsLimitsAndQuantities) {
    std::mt19937 rng(12345);
    std::uniform_int_distribution<int> price_ticks(9900, 10100);  // 99.00 .. 101.00
    std::uniform_int_distribution<int> qty_dist(1, 50);
    std::uniform_int_distribution<int> side_dist(0, 1);
    std::uniform_int_distribution<int> cancel_dist(0, 9);

    OrderBook book;
    std::unordered_map<uint64_t, Order> submitted;
    std::unordered_map<uint64_t, int> filled;
    std::vector<uint64_t> ids;

    for (uint64_t id = 1; id <= 20000; ++id) {
        if (!ids.empty() && cancel_dist(rng) == 0) {
            book.cancelOrder(ids[rng() % ids.size()]);  // may or may not still be resting
        }

        Order o = makeOrder(id, side_dist(rng) == 0 ? Side::BUY : Side::SELL,
                            price_ticks(rng) / 100.0, qty_dist(rng));
        submitted[id] = o;
        ids.push_back(id);

        for (const auto& t : book.addOrder(o)) {
            const Order& buy = submitted.at(t.buy_order_id);
            const Order& sell = submitted.at(t.sell_order_id);

            // Orders only trade when their limits cross, and never at a price
            // worse than either side's limit.
            ASSERT_GE(buy.price, sell.price);
            ASSERT_LE(t.price, buy.price);
            ASSERT_GE(t.price, sell.price);
            ASSERT_GT(t.quantity, 0);

            filled[t.buy_order_id] += t.quantity;
            filled[t.sell_order_id] += t.quantity;
        }
    }

    // No order is ever filled for more than its original quantity.
    for (const auto& [id, qty] : filled) {
        EXPECT_LE(qty, submitted.at(id).quantity) << "order " << id << " overfilled";
    }
}

TEST(OrderBookInvariants, BuyAndSellFillsBalance) {
    OrderBook book;
    std::mt19937 rng(7);
    std::uniform_int_distribution<int> qty_dist(1, 20);
    std::uniform_int_distribution<int> side_dist(0, 1);

    int buy_filled = 0;
    int sell_filled = 0;
    std::unordered_map<uint64_t, Side> side_of;

    for (uint64_t id = 1; id <= 5000; ++id) {
        Side s = side_dist(rng) == 0 ? Side::BUY : Side::SELL;
        side_of[id] = s;
        for (const auto& t : book.addOrder(makeOrder(id, s, 100.0, qty_dist(rng)))) {
            buy_filled += t.quantity;
            sell_filled += t.quantity;
            EXPECT_EQ(side_of.at(t.buy_order_id), Side::BUY);
            EXPECT_EQ(side_of.at(t.sell_order_id), Side::SELL);
        }
    }
    EXPECT_EQ(buy_filled, sell_filled);
}

// ---------------------------------------------------------------- malformed inputs and identity safety

TEST(OrderBookValidation, DuplicateRestingIdCannotOverwriteCancellationIndex) {
    OrderBook book;
    book.addOrder(makeOrder(7, Side::BUY, 99.0, 10));
    EXPECT_THROW(book.addOrder(makeOrder(7, Side::BUY, 98.0, 11)), std::invalid_argument);
    EXPECT_EQ(book.restingOrderCount(), 1u);
    EXPECT_TRUE(book.cancelOrder(7));
    EXPECT_EQ(book.restingOrderCount(), 0u);
    EXPECT_EQ(book.bidLevelCount(), 0u);
}

TEST(OrderBookValidation, FilledAndCancelledIdsCannotBeReused) {
    OrderBook book;
    book.addOrder(makeOrder(1, Side::SELL, 100.0, 5));
    book.addOrder(makeOrder(2, Side::BUY, 100.0, 5));
    EXPECT_THROW(book.addOrder(makeOrder(1, Side::SELL, 101.0, 5)), std::invalid_argument);
    EXPECT_THROW(book.addOrder(makeOrder(2, Side::BUY, 99.0, 5)), std::invalid_argument);
    book.addOrder(makeOrder(3, Side::BUY, 99.0, 10));
    ASSERT_TRUE(book.cancelOrder(3));
    EXPECT_THROW(book.addOrder(makeOrder(3, Side::SELL, 102.0, 5)), std::invalid_argument);
}

TEST(OrderBookValidation, InvalidInputsDoNotConsumeRestingLiquidity) {
    OrderBook book;
    book.addOrder(makeOrder(1, Side::SELL, 100.0, 10));
    EXPECT_THROW(book.addOrder(makeOrder(2, Side::BUY, 101.0, 0)), std::invalid_argument);
    EXPECT_THROW(book.addOrder(makeOrder(3, Side::BUY, 101.0, -4)), std::invalid_argument);
    EXPECT_THROW(book.addOrder(makeOrder(4, Side::BUY, 0.0, 4)), std::invalid_argument);
    EXPECT_THROW(book.addOrder(makeOrder(5, Side::BUY, -1.0, 4)), std::invalid_argument);
    EXPECT_THROW(book.addOrder(makeOrder(6, Side::BUY, std::numeric_limits<double>::infinity(), 4)), std::invalid_argument);
    EXPECT_THROW(book.addOrder(makeOrder(7, Side::BUY, std::numeric_limits<double>::quiet_NaN(), 4)), std::invalid_argument);
    EXPECT_THROW(book.addOrder(makeOrder(8, static_cast<Side>(99), 100.0, 4)), std::invalid_argument);
    EXPECT_EQ(book.restingOrderCount(), 1u);
    EXPECT_EQ(book.askLevelCount(), 1u);
    auto trades = book.addOrder(makeOrder(2, Side::BUY, 101.0, 10));
    ASSERT_EQ(trades.size(), 1u);
    EXPECT_EQ(trades[0].quantity, 10);
    EXPECT_EQ(book.restingOrderCount(), 0u);
}

TEST(OrderBookValidation, RejectedDuplicateDoesNotMatchAgainstOppositeSide) {
    OrderBook book;
    book.addOrder(makeOrder(1, Side::SELL, 100.0, 5));
    EXPECT_THROW(book.addOrder(makeOrder(1, Side::BUY, 105.0, 5)), std::invalid_argument);
    auto trades = book.addOrder(makeOrder(2, Side::BUY, 105.0, 5));
    ASSERT_EQ(trades.size(), 1u);
    EXPECT_EQ(trades[0].sell_order_id, 1u);
}


// ---------------------------------------------------------------- order reduction and read-only views

TEST(OrderBookAmend, ReduceRetainsOriginalFIFOPosition) {
    OrderBook book;
    book.addOrder(makeOrder(1, Side::SELL, 101.0, 10));
    book.addOrder(makeOrder(2, Side::SELL, 101.0, 10));
    EXPECT_TRUE(book.reduceOrder(1, 4));
    EXPECT_FALSE(book.reduceOrder(1, 4));
    EXPECT_FALSE(book.reduceOrder(1, 5));
    EXPECT_FALSE(book.reduceOrder(1, 0));
    EXPECT_FALSE(book.reduceOrder(999, 1));
    auto trades = book.addOrder(makeOrder(3, Side::BUY, 101.0, 7));
    ASSERT_EQ(trades.size(), 2u);
    EXPECT_EQ(trades[0].sell_order_id, 1u);
    EXPECT_EQ(trades[0].quantity, 4);
    EXPECT_EQ(trades[1].sell_order_id, 2u);
    EXPECT_EQ(trades[1].quantity, 3);
    EXPECT_EQ(book.restingOrderCount(), 1u);
}

TEST(OrderBookViews, SnapshotAndTopOfBookReflectFillsAndCancellations) {
    OrderBook book;
    EXPECT_FALSE(book.bestBid().has_value());
    EXPECT_FALSE(book.bestAsk().has_value());
    book.addOrder(makeOrder(1, Side::BUY, 99.0, 5));
    book.addOrder(makeOrder(2, Side::BUY, 100.0, 3));
    book.addOrder(makeOrder(3, Side::SELL, 102.0, 8));
    ASSERT_TRUE(book.bestBid().has_value());
    ASSERT_TRUE(book.bestAsk().has_value());
    EXPECT_DOUBLE_EQ(*book.bestBid(), 100.0);
    EXPECT_DOUBLE_EQ(*book.bestAsk(), 102.0);
    auto snapshot = book.restingOrders();
    ASSERT_EQ(snapshot.size(), 3u);
    EXPECT_EQ(snapshot[0].id, 2u);
    EXPECT_EQ(snapshot[1].id, 1u);
    EXPECT_EQ(snapshot[2].id, 3u);
    EXPECT_TRUE(book.cancelOrder(2));
    EXPECT_DOUBLE_EQ(*book.bestBid(), 99.0);
    book.addOrder(makeOrder(4, Side::BUY, 103.0, 8));
    EXPECT_FALSE(book.bestAsk().has_value());
    EXPECT_EQ(book.restingOrders().size(), 1u);
}

// ---------------------------------------------------------------- independent, deliberately simple oracle

namespace {

class ReferenceBook {
public:
    std::vector<Trade> add(Order incoming) {
        std::vector<Trade> trades;
        while (incoming.quantity > 0) {
            std::size_t best = resting.size();
            for (std::size_t i = 0; i < resting.size(); ++i) {
                const Order& candidate = resting[i];
                if (candidate.side == incoming.side) continue;
                const bool crosses = incoming.side == Side::BUY
                    ? incoming.price >= candidate.price : incoming.price <= candidate.price;
                if (!crosses) continue;
                if (best == resting.size() ||
                    (incoming.side == Side::BUY && candidate.price < resting[best].price) ||
                    (incoming.side == Side::SELL && candidate.price > resting[best].price)) {
                    best = i;
                }
                // A tie keeps the earlier arrival in the vector (FIFO).
            }
            if (best == resting.size()) break;
            Order& maker = resting[best];
            const int n = std::min(incoming.quantity, maker.quantity);
            if (incoming.side == Side::BUY)
                trades.push_back({incoming.id, maker.id, maker.price, n});
            else
                trades.push_back({maker.id, incoming.id, maker.price, n});
            incoming.quantity -= n;
            maker.quantity -= n;
            if (maker.quantity == 0) resting.erase(resting.begin() + best);
        }
        if (incoming.quantity > 0) resting.push_back(incoming);
        return trades;
    }

    bool cancel(uint64_t id) {
        for (auto it = resting.begin(); it != resting.end(); ++it) {
            if (it->id == id) { resting.erase(it); return true; }
        }
        return false;
    }

    bool reduce(uint64_t id, int quantity) {
        for (auto& order : resting) {
            if (order.id == id && quantity > 0 && quantity < order.quantity) {
                order.quantity = quantity;
                return true;
            }
        }
        return false;
    }

    std::vector<Trade> amend(uint64_t id, double price, int quantity) {
        // Deliberately simple reference logic, independent of production indexes.
        for (std::size_t i = 0; i < resting.size(); ++i) {
            if (resting[i].id != id) continue;
            Order candidate = resting[i];
            if (candidate.price == price && quantity <= candidate.quantity) {
                resting[i].quantity = quantity;
                return {};
            }
            resting.erase(resting.begin() + static_cast<std::ptrdiff_t>(i));
            candidate.price = price;
            candidate.quantity = quantity;
            return add(candidate);
        }
        throw std::invalid_argument("oracle amendment target is absent");
    }

    std::vector<Order> snapshot() const {
        auto result = resting;
        std::stable_sort(result.begin(), result.end(), [](const Order& a, const Order& b) {
            if (a.side != b.side) return a.side == Side::BUY;
            if (a.price != b.price) return a.side == Side::BUY ? a.price > b.price : a.price < b.price;
            return false; // stable_sort keeps FIFO for equal-price orders
        });
        return result;
    }

    std::vector<Order> resting;
};

void compareBookStates(const OrderBook& actual, const ReferenceBook& expected) {
    const auto left = actual.restingOrders();
    const auto right = expected.snapshot();
    ASSERT_EQ(left.size(), right.size());
    ASSERT_EQ(actual.restingOrderCount(), right.size());
    for (std::size_t i = 0; i < right.size(); ++i) {
        EXPECT_EQ(left[i].id, right[i].id);
        EXPECT_EQ(left[i].side, right[i].side);
        EXPECT_DOUBLE_EQ(left[i].price, right[i].price);
        EXPECT_EQ(left[i].quantity, right[i].quantity);
    }
    if (left.empty()) {
        EXPECT_FALSE(actual.bestBid().has_value());
        EXPECT_FALSE(actual.bestAsk().has_value());
    } else {
        const auto firstBid = std::find_if(right.begin(), right.end(), [](const Order& x) {return x.side == Side::BUY;});
        const auto firstAsk = std::find_if(right.begin(), right.end(), [](const Order& x) {return x.side == Side::SELL;});
        EXPECT_EQ(actual.bestBid().has_value(), firstBid != right.end());
        EXPECT_EQ(actual.bestAsk().has_value(), firstAsk != right.end());
        if (firstBid != right.end()) EXPECT_DOUBLE_EQ(*actual.bestBid(), firstBid->price);
        if (firstAsk != right.end()) EXPECT_DOUBLE_EQ(*actual.bestAsk(), firstAsk->price);
        if (firstBid != right.end() && firstAsk != right.end()) EXPECT_LT(firstBid->price, firstAsk->price);
    }
}

} // namespace

TEST(OrderBookDifferential, SeededMixedCommandsMatchIndependentOracle) {
    for (uint32_t seed : {7u, 42u, 99u, 2026u, 65535u}) {
        SCOPED_TRACE(seed);
        std::mt19937 rng(seed);
        std::uniform_int_distribution<int> op(0, 9);
        std::uniform_int_distribution<int> ticks(9900, 10100);
        std::uniform_int_distribution<int> qty(1, 50);
        OrderBook actual;
        ReferenceBook oracle;
        uint64_t nextId = 1;
        for (int step = 0; step < 3000; ++step) {
            SCOPED_TRACE(step);
            const int choice = op(rng);
            if (choice <= 6 || oracle.resting.empty()) {
                const Order order{nextId++, (rng() % 2) ? Side::BUY : Side::SELL,
                    ticks(rng) / 100.0, qty(rng), static_cast<uint64_t>(step)};
                const auto got = actual.addOrder(order);
                const auto expected = oracle.add(order);
                ASSERT_EQ(got.size(), expected.size());
                for (std::size_t i = 0; i < got.size(); ++i) {
                    EXPECT_EQ(got[i].buy_order_id, expected[i].buy_order_id);
                    EXPECT_EQ(got[i].sell_order_id, expected[i].sell_order_id);
                    EXPECT_DOUBLE_EQ(got[i].price, expected[i].price);
                    EXPECT_EQ(got[i].quantity, expected[i].quantity);
                }
            } else {
                const uint64_t id = oracle.resting[rng() % oracle.resting.size()].id;
                if (choice <= 8) {
                    EXPECT_EQ(actual.cancelOrder(id), oracle.cancel(id));
                } else {
                    const int newQuantity = qty(rng);
                    EXPECT_EQ(actual.reduceOrder(id, newQuantity), oracle.reduce(id, newQuantity));
                }
            }
            compareBookStates(actual, oracle);
        }
    }
}


// ---------------------------------------------------------------- integer tick price grid (0.01)

TEST(OrderBookPriceTicks, AdjacentCentTicksStayDistinctAndCrossCorrectly) {
    OrderBook book;
    book.addOrder(makeOrder(1, Side::SELL, 100.02, 3));
    book.addOrder(makeOrder(2, Side::SELL, 100.01, 4));
    EXPECT_EQ(book.askLevelCount(), 2u);
    ASSERT_TRUE(book.bestAsk().has_value());
    EXPECT_DOUBLE_EQ(*book.bestAsk(), 100.01);
    const auto trades = book.addOrder(makeOrder(3, Side::BUY, 100.01, 4));
    ASSERT_EQ(trades.size(), 1u);
    EXPECT_EQ(trades[0].sell_order_id, 2u);
    EXPECT_DOUBLE_EQ(trades[0].price, 100.01);
    ASSERT_TRUE(book.bestAsk().has_value());
    EXPECT_DOUBLE_EQ(*book.bestAsk(), 100.02);
}

TEST(OrderBookPriceTicks, RejectFractionalTicksWithoutMutatingBookOrReusingId) {
    OrderBook book;
    book.addOrder(makeOrder(1, Side::SELL, 101.00, 9));
    EXPECT_THROW(book.addOrder(makeOrder(2, Side::BUY, 101.005, 9)), std::invalid_argument);
    EXPECT_THROW(book.addOrder(makeOrder(3, Side::BUY, 0.001, 9)), std::invalid_argument);
    EXPECT_THROW(book.addOrder(makeOrder(4, Side::BUY, 1e15, 9)), std::invalid_argument);
    EXPECT_EQ(book.restingOrderCount(), 1u);
    auto trades = book.addOrder(makeOrder(2, Side::BUY, 101.00, 9));
    ASSERT_EQ(trades.size(), 1u);
    EXPECT_EQ(trades[0].quantity, 9);
}

TEST(OrderBookPriceTicks, DecimalBoundaryAndCancellationHaveStableIndex) {
    OrderBook book;
    book.addOrder(makeOrder(1, Side::BUY, 0.01, 11));
    book.addOrder(makeOrder(2, Side::BUY, 0.02, 12));
    book.addOrder(makeOrder(3, Side::SELL, 0.03, 13));
    EXPECT_DOUBLE_EQ(*book.bestBid(), 0.02);
    EXPECT_TRUE(book.cancelOrder(2));
    EXPECT_DOUBLE_EQ(*book.bestBid(), 0.01);
    EXPECT_TRUE(book.cancelOrder(1));
    EXPECT_FALSE(book.bestBid().has_value());
    EXPECT_DOUBLE_EQ(*book.bestAsk(), 0.03);
}


// ---------------------------------------------------------------- deterministic command-log replay

namespace {
struct ReplayCommand {
    int kind; // 0: submit, 1: cancel, 2: reduce, 3: amend
    Order order;
    uint64_t target;
    int quantity;
    double new_price = 0.0;
};

uint64_t updateDigest(uint64_t hash, uint64_t value) {
    // FNV-1a over a canonical sequence of 64-bit integers (little-endian bytes).
    for (int i = 0; i < 8; ++i) {
        hash ^= (value & 0xffu);
        hash *= 1099511628211ULL;
        value >>= 8;
    }
    return hash;
}

uint64_t digestBook(const OrderBook& book) {
    uint64_t hash = 14695981039346656037ULL;
    for (const auto& order : book.restingOrders()) {
        hash = updateDigest(hash, order.id);
        hash = updateDigest(hash, order.side == Side::BUY ? 1u : 2u);
        hash = updateDigest(hash, static_cast<uint64_t>(std::llround(order.price * 100.0)));
        hash = updateDigest(hash, static_cast<uint64_t>(order.quantity));
    }
    return hash;
}

uint64_t applyCommand(OrderBook& book, const ReplayCommand& command, uint64_t digest) {
    digest = updateDigest(digest, static_cast<uint64_t>(command.kind));
    if (command.kind == 0) {
        const auto trades = book.addOrder(command.order);
        digest = updateDigest(digest, trades.size());
        for (const auto& trade : trades) {
            digest = updateDigest(digest, trade.buy_order_id);
            digest = updateDigest(digest, trade.sell_order_id);
            digest = updateDigest(digest, static_cast<uint64_t>(std::llround(trade.price * 100.0)));
            digest = updateDigest(digest, static_cast<uint64_t>(trade.quantity));
        }
    } else if (command.kind == 1) {
        digest = updateDigest(digest, book.cancelOrder(command.target) ? 1u : 0u);
    } else if (command.kind == 2) {
        digest = updateDigest(digest, book.reduceOrder(command.target, command.quantity) ? 1u : 0u);
    } else {
        try {
            const auto trades = book.amendOrder(command.target, command.new_price, command.quantity);
            digest = updateDigest(digest, trades.size());
            for (const auto& trade : trades) {
                digest = updateDigest(digest, trade.buy_order_id);
                digest = updateDigest(digest, trade.sell_order_id);
                digest = updateDigest(digest, static_cast<uint64_t>(std::llround(trade.price * 100.0)));
                digest = updateDigest(digest, static_cast<uint64_t>(trade.quantity));
            }
        } catch (const std::invalid_argument&) {
            // Historic or filled IDs cannot be amended; rejected commands
            // remain in the replay log and have deterministic outcomes.
            digest = updateDigest(digest, UINT64_MAX);
        }
    }
    return digest;
}
} // namespace

TEST(OrderBookReplay, RepeatedMixedCommandLogRebuildsIdenticalTradesAndBook) {
    std::mt19937 rng(20261215);
    std::uniform_int_distribution<int> choice(0, 9);
    std::uniform_int_distribution<int> ticks(9900, 10100);
    std::uniform_int_distribution<int> sizes(1, 100);
    std::vector<ReplayCommand> log;
    log.reserve(5000);
    uint64_t nextId = 1;
    for (int i = 0; i < 5000; ++i) {
        const int kind = choice(rng);
        if (kind < 7 || nextId == 1) {
            log.push_back({0, Order{nextId++, rng() % 2 ? Side::BUY : Side::SELL,
                ticks(rng) / 100.0, sizes(rng), static_cast<uint64_t>(i)}, 0, 0});
        } else {
            const auto target = 1u + (rng() % (nextId - 1));
            log.push_back({kind < 8 ? 1 : kind < 9 ? 2 : 3,
                Order{0, Side::BUY, 1.0, 1, 0}, target, sizes(rng), ticks(rng) / 100.0});
        }
    }
    uint64_t referenceTrades = 0;
    uint64_t referenceBook = 0;
    for (int pass = 0; pass < 5; ++pass) {
        OrderBook book;
        uint64_t tradesDigest = 14695981039346656037ULL;
        for (const auto& command : log) tradesDigest = applyCommand(book, command, tradesDigest);
        const uint64_t stateDigest = digestBook(book);
        if (pass == 0) {
            referenceTrades = tradesDigest;
            referenceBook = stateDigest;
        } else {
            EXPECT_EQ(tradesDigest, referenceTrades);
            EXPECT_EQ(stateDigest, referenceBook);
        }
    }
}


// ---------------------------------------------------------------- full price/quantity amendments

TEST(OrderBookAmend, IncreasingQuantityAtSamePriceLosesFIFOPosition) {
    OrderBook book;
    book.addOrder(makeOrder(1, Side::SELL, 100.00, 4));
    book.addOrder(makeOrder(2, Side::SELL, 100.00, 6));
    EXPECT_TRUE(book.amendOrder(1, 100.00, 10).empty());
    const auto trades = book.addOrder(makeOrder(3, Side::BUY, 100.00, 9));
    ASSERT_EQ(trades.size(), 2u);
    EXPECT_EQ(trades[0].sell_order_id, 2u);
    EXPECT_EQ(trades[0].quantity, 6);
    EXPECT_EQ(trades[1].sell_order_id, 1u);
    EXPECT_EQ(trades[1].quantity, 3);
    EXPECT_EQ(book.restingOrderCount(), 1u);
}

TEST(OrderBookAmend, PriceChangeLosesPositionAndCanImmediatelyTrade) {
    OrderBook book;
    book.addOrder(makeOrder(1, Side::BUY, 99.00, 8));
    book.addOrder(makeOrder(2, Side::BUY, 99.00, 8));
    book.addOrder(makeOrder(3, Side::SELL, 101.00, 5));
    EXPECT_TRUE(book.amendOrder(1, 99.01, 8).empty());
    ASSERT_TRUE(book.bestBid().has_value());
    EXPECT_DOUBLE_EQ(*book.bestBid(), 99.01);
    const auto trades = book.amendOrder(1, 101.00, 8);
    ASSERT_EQ(trades.size(), 1u);
    EXPECT_EQ(trades[0].buy_order_id, 1u);
    EXPECT_EQ(trades[0].sell_order_id, 3u);
    EXPECT_DOUBLE_EQ(trades[0].price, 101.00);
    EXPECT_EQ(trades[0].quantity, 5);
    const auto snapshot = book.restingOrders();
    ASSERT_EQ(snapshot.size(), 2u);
    EXPECT_EQ(snapshot[0].id, 1u);
    EXPECT_EQ(snapshot[0].quantity, 3);
    EXPECT_EQ(snapshot[1].id, 2u);
}

TEST(OrderBookAmend, InvalidAmendmentsLeaveOrderIntact) {
    OrderBook book;
    book.addOrder(makeOrder(1, Side::SELL, 100.00, 10));
    EXPECT_THROW(book.amendOrder(1, 100.005, 5), std::invalid_argument);
    EXPECT_THROW(book.amendOrder(1, 100.00, 0), std::invalid_argument);
    EXPECT_THROW(book.amendOrder(44, 100.00, 5), std::invalid_argument);
    EXPECT_TRUE(book.amendOrder(1, 100.00, 10).empty()); // no change
    auto trades = book.addOrder(makeOrder(2, Side::BUY, 100.00, 10));
    ASSERT_EQ(trades.size(), 1u);
    EXPECT_EQ(trades[0].quantity, 10);
}

// ---------------------------------------------------------------- randomized amendments against an independent oracle
TEST(OrderBookDifferential, MixedAmendsPreserveMatchingAndPriority) {
    for (uint32_t seed : {11u, 31u, 73u, 2027u}) {
        SCOPED_TRACE(seed);
        std::mt19937 rng(seed);
        std::uniform_int_distribution<int> op(0, 99);
        std::uniform_int_distribution<int> ticks(9900, 10100);
        std::uniform_int_distribution<int> qty(1, 75);
        OrderBook actual;
        ReferenceBook oracle;
        uint64_t nextId = 1;
        for (int step = 0; step < 2500; ++step) {
            SCOPED_TRACE(step);
            const int action = op(rng);
            std::vector<Trade> got, expected;
            if (action < 55 || oracle.resting.empty()) {
                const Order order{nextId++, rng() % 2 ? Side::BUY : Side::SELL,
                    ticks(rng) / 100.0, qty(rng), static_cast<uint64_t>(step)};
                got = actual.addOrder(order);
                expected = oracle.add(order);
            } else {
                const Order target = oracle.resting[rng() % oracle.resting.size()];
                if (action < 70) {
                    EXPECT_EQ(actual.cancelOrder(target.id), oracle.cancel(target.id));
                } else if (action < 80) {
                    const int n = qty(rng);
                    EXPECT_EQ(actual.reduceOrder(target.id, n), oracle.reduce(target.id, n));
                } else {
                    // Exercise same-price decreases, increases that lose FIFO,
                    // repricing without crossing, and aggressive crossing prices.
                    const double price = action < 85 ? target.price : ticks(rng) / 100.0;
                    const int n = action < 85 ? std::max(1, target.quantity / 2) :
                        action < 90 ? target.quantity + 1 : qty(rng);
                    got = actual.amendOrder(target.id, price, n);
                    expected = oracle.amend(target.id, price, n);
                }
            }
            ASSERT_EQ(got.size(), expected.size());
            for (std::size_t i = 0; i < got.size(); ++i) {
                EXPECT_EQ(got[i].buy_order_id, expected[i].buy_order_id);
                EXPECT_EQ(got[i].sell_order_id, expected[i].sell_order_id);
                EXPECT_DOUBLE_EQ(got[i].price, expected[i].price);
                EXPECT_EQ(got[i].quantity, expected[i].quantity);
            }
            compareBookStates(actual, oracle);
        }
    }
}


// ---------------------------------------------------------------- deep-copy consistency and iterator independence
TEST(OrderBookCopy, DeepCopyRetainsFIFOAndIndependentCancellationIndex) {
    OrderBook original;
    original.addOrder(makeOrder(1,Side::SELL,100.0,8));
    original.addOrder(makeOrder(2,Side::SELL,100.0,6));
    original.addOrder(makeOrder(3,Side::BUY,99.0,5));
    original.addOrder(makeOrder(4,Side::BUY,100.0,3)); // partially fill 1
    ASSERT_EQ(original.restingOrderCount(),3u);

    OrderBook clone(original);
    EXPECT_EQ(clone.restingOrders().size(),original.restingOrders().size());
    EXPECT_EQ(clone.restingQuantity(1).value(),5);
    EXPECT_TRUE(clone.cancelOrder(2)); // iterators must target clone, not original
    EXPECT_FALSE(clone.cancelOrder(2));
    EXPECT_TRUE(original.restingQuantity(2).has_value());
    EXPECT_EQ(clone.restingOrderCount(),2u);
    EXPECT_EQ(original.restingOrderCount(),3u);
    auto fills=clone.addOrder(makeOrder(5,Side::BUY,100.0,5));
    ASSERT_EQ(fills.size(),1u);
    EXPECT_EQ(fills[0].sell_order_id,1u);
    EXPECT_EQ(fills[0].quantity,5);
    EXPECT_EQ(original.restingQuantity(1).value(),5);
    EXPECT_FALSE(clone.restingQuantity(1).has_value());
    EXPECT_THROW(clone.addOrder(makeOrder(4,Side::BUY,99.0,1)),std::invalid_argument);
    EXPECT_THROW(clone.addOrder(makeOrder(2,Side::SELL,101.0,1)),std::invalid_argument);
}

TEST(OrderBookCopy, ClonedPriceLevelsPreserveOrderAndAmendPriority) {
    OrderBook original;
    original.addOrder(makeOrder(1,Side::BUY,99.0,4));
    original.addOrder(makeOrder(2,Side::BUY,100.0,4));
    original.addOrder(makeOrder(3,Side::BUY,100.0,5));
    original.addOrder(makeOrder(4,Side::SELL,102.0,3));
    OrderBook clone(original);
    const auto snapshot=clone.restingOrders();
    ASSERT_EQ(snapshot.size(),4u);
    EXPECT_EQ(snapshot[0].id,2u);
    EXPECT_EQ(snapshot[1].id,3u);
    EXPECT_EQ(snapshot[2].id,1u);
    EXPECT_EQ(snapshot[3].id,4u);
    EXPECT_TRUE(clone.amendOrder(2,100.0,9).empty()); // increased size loses FIFO
    auto fills=clone.addOrder(makeOrder(5,Side::SELL,100.0,5));
    ASSERT_EQ(fills.size(),1u);
    EXPECT_EQ(fills[0].buy_order_id,3u);
    EXPECT_EQ(fills[0].quantity,5);
    EXPECT_EQ(original.restingOrderCount(),4u);
}

TEST(OrderBookCopy, EmptyCloneAndFullyFilledIdsRemainIndependent) {
    OrderBook original;
    original.addOrder(makeOrder(1,Side::SELL,100.0,4));
    original.addOrder(makeOrder(2,Side::BUY,100.0,4));
    ASSERT_EQ(original.restingOrderCount(),0u);
    OrderBook clone(original);
    EXPECT_EQ(clone.restingOrderCount(),0u);
    EXPECT_FALSE(clone.bestAsk().has_value());
    EXPECT_THROW(clone.addOrder(makeOrder(1,Side::BUY,98.0,1)),std::invalid_argument);
    EXPECT_THROW(clone.addOrder(makeOrder(2,Side::BUY,98.0,1)),std::invalid_argument);
    clone.addOrder(makeOrder(3,Side::BUY,98.0,1));
    EXPECT_EQ(clone.restingOrderCount(),1u);
    EXPECT_EQ(original.restingOrderCount(),0u);
}
