#pragma once
// Experimental single-writer batch-to-matcher adapter.
// The version-2 framed batch journal is authoritative. Only complete valid
// frames are replayed after a restart. All changes are applied to the live
// in-memory matcher only AFTER appendCommitted() returns from fsync.
//
// Preflight deliberately replays history into a temporary engine to validate
// every command in a batch before persistence. This is O(history) per batch,
// suitable for correctness experiments, NOT high-throughput execution.
#include "committed_batch_journal.h"
#include "order_book.h"
#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <vector>

namespace loblog {
namespace framed {

class JournaledBatchOrderBook {
public:
    explicit JournaledBatchOrderBook(const std::string& path) : journal_(path) {
        for (const auto& cmd : journal_.records()) apply(book_,seen_,cmd);
    }
    // Simulated process interruption exactly AFTER the journal's fsync, before
    // any command is applied. It is not a physical power-failure simulation.
    std::vector<Trade> executeBatch(const std::vector<Command>& batch,
                                   bool simulate_crash_after_commit=false) {
        if (poisoned_) throw std::runtime_error("restart/replay required");
        if (batch.empty() || batch.size()>kMaxBatch)
            throw std::invalid_argument("batch must contain 1 to 4096 commands");

        // Preflight *the complete ordered batch*, including interactions
        // among its own orders. Rejecting a late invalid command must not
        // write even an early command from this batch to durable storage.
        OrderBook preview;
        std::unordered_set<uint64_t> previewSeen;
        for (const auto& historic : journal_.records())
            apply(preview,previewSeen,historic);
        for (const auto& cmd : batch)
            apply(preview,previewSeen,cmd);

        try {
            journal_.appendCommitted(batch); // one fsync for complete frame
        } catch (...) {
            poisoned_=true; // ambiguous persistence, even if fsync failed
            throw;
        }
        if (simulate_crash_after_commit) {
            poisoned_=true;
            throw std::runtime_error("simulated crash after committed batch");
        }

        std::vector<Trade> trades;
        try {
            for(const auto& cmd : batch) {
                auto fills=apply(book_,seen_,cmd);
                trades.insert(trades.end(),fills.begin(),fills.end());
            }
        } catch(...) {
            poisoned_=true; // never append another batch to an uncertain state
            throw;
        }
        return trades;
    }
    const OrderBook& book() const { return book_; }
    std::size_t loggedCommands() const { return journal_.records().size(); }
    uint64_t committedBatches() const { return journal_.committedBatches(); }
    bool requiresRestart() const { return poisoned_; }

private:
    static void validatePrice(int64_t ticks) {
        if(ticks<=0 || static_cast<uint64_t>(ticks)>9007199254740991ULL)
            throw std::invalid_argument("price outside 0.01 tick engine range");
    }
    static std::vector<Trade> apply(OrderBook& book,
                                     std::unordered_set<uint64_t>& seen,
                                     const Command& cmd) {
        (void)encode(cmd);
        if(cmd.kind==Kind::Submit) {
            validatePrice(cmd.price_ticks);
            if(seen.count(cmd.id)) throw std::invalid_argument("duplicate order id");
            auto fills=book.addOrder({cmd.id,cmd.side==0?Side::BUY:Side::SELL,
                                     cmd.price_ticks/100.0,cmd.quantity,cmd.id});
            seen.insert(cmd.id);
            return fills;
        }
        const auto resting=book.restingQuantity(cmd.id);
        if(!resting) throw std::invalid_argument("target order is not resting");
        switch(cmd.kind) {
            case Kind::Cancel:
                if(!book.cancelOrder(cmd.id)) throw std::runtime_error("cancel failed");
                return {};
            case Kind::Reduce:
                if(cmd.quantity>=*resting)
                    throw std::invalid_argument("reduction requires smaller quantity");
                if(!book.reduceOrder(cmd.id,cmd.quantity))
                    throw std::runtime_error("reduce failed");
                return {};
            case Kind::Amend:
                validatePrice(cmd.price_ticks);
                return book.amendOrder(cmd.id,cmd.price_ticks/100.0,cmd.quantity);
            default:
                throw std::invalid_argument("unknown command type");
        }
    }

    CommittedBatchJournal journal_;
    OrderBook book_;
    std::unordered_set<uint64_t> seen_;
    bool poisoned_=false;
};
} // namespace framed
} // namespace loblog
