#pragma once
// Experimental single-writer batch-to-matcher adapter.
// The version-2 framed batch journal is authoritative. Only complete valid
// frames are replayed after a restart. All changes are applied to the live
// in-memory matcher only AFTER appendCommitted() returns from fsync.
//
// Preflight clones the current matcher state and validates the complete
// candidate batch against that independent copy. This is O(resting orders +
// historic unique IDs + batch cost), not O(all historic matching commands).
// Still not a zero-allocation/production low-latency path.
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
    struct Receipt {
        uint64_t batch_sequence;
        bool duplicate;
        std::vector<Trade> trades;
    };
    explicit JournaledBatchOrderBook(const std::string& path) : journal_(path) {
        for (uint64_t seq=1;seq<=journal_.committedBatches();++seq) {
            std::vector<Trade> trades;
            for (const auto& cmd : journal_.batchAt(seq)) {
                auto fills=apply(book_,seen_,cmd);
                trades.insert(trades.end(),fills.begin(),fills.end());
            }
            receipts_.push_back(std::move(trades));
        }
    }
    // Ordered client retry protocol: sequence 1,2,... is a single writer's
    // durable request identity. Retries must have byte-identical commands.
    // A same-sequence retry returns reconstructed trade outcomes without
    // writing or matching again; gaps and conflicts are rejected.
    Receipt executeBatchWithSequence(uint64_t sequence,
                                     const std::vector<Command>& batch,
                                     bool simulate_crash_after_commit=false) {
        if (poisoned_) throw std::runtime_error("restart/replay required");
        if (sequence==0) throw std::invalid_argument("batch sequence starts at 1");
        if (sequence<=journal_.committedBatches()) {
            const auto& stored=journal_.batchAt(sequence);
            if (batch.size()!=stored.size())
                throw std::invalid_argument("conflicting batch retry");
            for (std::size_t i=0;i<batch.size();++i) {
                if(encode(batch[i])!=encode(stored[i]))
                    throw std::invalid_argument("conflicting batch retry");
            }
            return {sequence,true,receipts_.at(static_cast<std::size_t>(sequence-1))};
        }
        if (sequence!=journal_.committedBatches()+1)
            throw std::invalid_argument("batch sequence gap");
        return {sequence,false,executeBatch(batch,simulate_crash_after_commit)};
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
        OrderBook preview(book_);
        std::unordered_set<uint64_t> previewSeen(seen_);
        for (const auto& cmd : batch)
            apply(preview,previewSeen,cmd);

        receipts_.reserve(receipts_.size()+1); // before the persistence boundary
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
            receipts_.push_back(trades);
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
    std::vector<std::vector<Trade>> receipts_;
    bool poisoned_=false;
};
} // namespace framed
} // namespace loblog
