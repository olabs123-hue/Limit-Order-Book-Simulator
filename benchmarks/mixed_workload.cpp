// Synthetic single-thread mixed-workload benchmark. Not an exchange latency SLO.
#include "order_book.h"
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <random>
#include <vector>

using Clock = std::chrono::steady_clock;

struct Samples {
    std::vector<long long> ns;
    uint64_t count = 0;
    uint64_t successful = 0;
    void add(long long nanos, bool ok = true) {
        ns.push_back(nanos);
        ++count;
        if (ok) ++successful;
    }
    void report(const char* kind) {
        if (ns.empty()) return;
        std::sort(ns.begin(), ns.end());
        const auto percentile = [this](std::size_t n, std::size_t d) {
            const std::size_t index = (ns.size() - 1) * n / d;
            return ns[index];
        };
        std::cout << kind << ": attempts=" << count
                  << " success=" << successful
                  << " p50_ns=" << percentile(50, 100)
                  << " p99_ns=" << percentile(99, 100)
                  << " p99_9_ns=" << percentile(999, 1000)
                  << " max_ns=" << ns.back() << '\\n';
    }
};

int main() {
    constexpr int operations = 100000;
    std::mt19937_64 rng(20261215);
    std::uniform_int_distribution<int> action(0, 99);
    std::uniform_int_distribution<int> priceTicks(9950, 10050);
    std::uniform_int_distribution<int> quantity(1, 50);
    OrderBook book;
    Samples adds, cancels, reductions;
    std::vector<uint64_t> previouslySubmitted;
    previouslySubmitted.reserve(operations);
    uint64_t nextId = 1;
    const auto fullStart = Clock::now();
    for (int i = 0; i < operations; ++i) {
        const int op = action(rng);
        if (op < 60 || previouslySubmitted.empty()) {
            const Order order{nextId++, (rng() & 1) ? Side::BUY : Side::SELL,
                priceTicks(rng) / 100.0, quantity(rng), static_cast<uint64_t>(i)};
            previouslySubmitted.push_back(order.id);
            const auto start = Clock::now();
            auto trades = book.addOrder(order);
            const auto stop = Clock::now();
            adds.add(std::chrono::duration_cast<std::chrono::nanoseconds>(stop - start).count());
        } else {
            // Candidate IDs deliberately include old, filled and cancelled orders;
            // the success counts distinguish hits from misses.
            const uint64_t id = previouslySubmitted[rng() % previouslySubmitted.size()];
            const auto start = Clock::now();
            bool ok = op < 90 ? book.cancelOrder(id) : book.reduceOrder(id, 1);
            const auto stop = Clock::now();
            const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(stop - start).count();
            if (op < 90) cancels.add(ns, ok);
            else reductions.add(ns, ok);
        }
    }
    const double seconds = std::chrono::duration<double>(Clock::now() - fullStart).count();
    std::cout << "Synthetic mixed workload, seed=20261215, single-thread, 100000 operations\\n";
    std::cout << "Overall wall throughput including RNG/timing overhead: " << operations / seconds << " ops/s\\n";
    adds.report("submit");
    cancels.report("cancel");
    reductions.report("reduce");
    std::cout << "Final resting orders: " << book.restingOrderCount() << '\\n';
}
