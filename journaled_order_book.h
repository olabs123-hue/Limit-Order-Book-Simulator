#pragma once
// Single-process write-ahead command executor for the educational OrderBook.
// Successful commands are fsync'd before modifying in-memory state.
// A failure after the journal boundary makes the instance unusable;
// restart/replay from an empty OrderBook is required.
#include "durable_command_log.h"
#include "order_book.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <vector>

namespace loblog {

class JournaledOrderBook {
public:
    explicit JournaledOrderBook(const std::string& path) : journal_(path) {
        for (const auto& cmd : journal_.records()) {
            validate(cmd);
            apply(cmd);
        }
    }

    // Crash injection is explicitly for tests. A real process termination at
    // this boundary is reproduced by reopening the same journal in a new
    // process; no claim of end-to-end atomic execution is made.
    std::vector<Trade> execute(const Command& cmd, bool simulate_crash_after_append=false) {
        if (poisoned_) throw std::runtime_error("executor requires restart/replay");
        validate(cmd); // rejected requests never enter a healthy journal
        try {
            journal_.append(cmd); // fsync before changing matching state
        } catch (...) {
            poisoned_=true; // uncertain durability after short write/fsync
            throw;
        }
        if (simulate_crash_after_append) {
            poisoned_=true;
            throw std::runtime_error("simulated crash after durable append");
        }
        try {
            return apply(cmd);
        } catch (...) {
            // Journal may contain the command; fail closed so caller cannot
            // append subsequent commands before reconstructing from the log.
            poisoned_=true;
            throw;
        }
    }

    const OrderBook& book() const { return book_; }
    std::size_t loggedCommands() const { return journal_.records().size(); }
    bool requiresRestart() const { return poisoned_; }

private:
    void validate(const Command& cmd) const {
        // The record layer verifies fixed-record semantics. Additional
        // constraints must also hold for the matching engine's decimal API.
        (void)encode(cmd);
        if (cmd.kind==Kind::Submit || cmd.kind==Kind::Amend) {
            if (cmd.price_ticks<=0 ||
                static_cast<uint64_t>(cmd.price_ticks)>9007199254740991ULL)
                throw std::invalid_argument("price ticks outside engine range");
        }
        if (cmd.kind==Kind::Submit) {
            if (seen_.count(cmd.id)) throw std::invalid_argument("duplicate order id");
            return;
        }
        const auto orders=book_.restingOrders();
        const auto it=std::find_if(orders.begin(),orders.end(),
            [&](const Order& o){return o.id==cmd.id;});
        if(it==orders.end()) throw std::invalid_argument("order is not resting");
        if (cmd.kind==Kind::Reduce && cmd.quantity>=it->quantity)
            throw std::invalid_argument("reduce quantity must be smaller");
    }

    std::vector<Trade> apply(const Command& cmd) {
        switch(cmd.kind) {
            case Kind::Submit: {
                auto trades=book_.addOrder({cmd.id,
                    cmd.side==0 ? Side::BUY : Side::SELL,
                    cmd.price_ticks/100.0,cmd.quantity,cmd.id});
                seen_.insert(cmd.id);
                return trades;
            }
            case Kind::Cancel:
                if (!book_.cancelOrder(cmd.id))
                    throw std::runtime_error("replay cancel unexpectedly failed");
                return {};
            case Kind::Reduce:
                if (!book_.reduceOrder(cmd.id,cmd.quantity))
                    throw std::runtime_error("replay reduce unexpectedly failed");
                return {};
            case Kind::Amend:
                return book_.amendOrder(cmd.id,cmd.price_ticks/100.0,cmd.quantity);
        }
        throw std::invalid_argument("unknown journal command kind");
    }
    Journal journal_;
    OrderBook book_;
    std::unordered_set<uint64_t> seen_;
    bool poisoned_=false;
};
} // namespace loblog
