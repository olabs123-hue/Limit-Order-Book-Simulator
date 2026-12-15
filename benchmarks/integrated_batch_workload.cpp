// Matched synthetic execution workload: in-memory OrderBook vs integrated
// JournaledBatchOrderBook. Includes matching fills, cancellation, reduction
// and price amendments. Includes one fsync per 8-command batch in journaled
// mode. No networking, settlement, acknowledgement protocol or recovery time.
#include "journaled_batch_order_book.h"
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <string>
#include <unistd.h>
#include <vector>

using Clock=std::chrono::steady_clock;
using loblog::Command;
using loblog::Kind;
constexpr std::size_t kBatches=96;
constexpr std::size_t kCommandsPerBatch=8;

struct Trial {
    std::vector<double> batch_us;
    double wall_seconds=0;
    uint64_t fills=0;
    uint64_t total_fill_quantity=0;
    std::size_t resting=0;
    void record(const std::vector<Trade>& trades) {
        fills+=trades.size();
        for(const auto& trade:trades) total_fill_quantity+=trade.quantity;
    }
    void report(const char* mode,int trial) {
        std::sort(batch_us.begin(),batch_us.end());
        auto percentile=[this](std::size_t n,std::size_t d) {
            return batch_us[(batch_us.size()-1)*n/d];
        };
        std::cout<<std::fixed<<std::setprecision(3)
                 <<mode<<" trial="<<trial
                 <<" batches="<<kBatches
                 <<" commands="<<(kBatches*kCommandsPerBatch)
                 <<" commands_per_s="<<((kBatches*kCommandsPerBatch)/wall_seconds)
                 <<" batch_p50_us="<<percentile(50,100)
                 <<" batch_p99_us="<<percentile(99,100)
                 <<" batch_max_us="<<batch_us.back()
                 <<" trades="<<fills
                 <<" filled_quantity="<<total_fill_quantity
                 <<" final_resting="<<resting<<"\n";
    }
};
struct TemporaryPath {
    std::string path;
    TemporaryPath() {
        char p[]="/tmp/lob-integrated-bench-XXXXXX";
        int fd=::mkstemp(p);
        if(fd<0) throw std::runtime_error("mkstemp failed");
        ::close(fd);
        path=p;
    }
    ~TemporaryPath() { ::unlink(path.c_str()); }
};
std::vector<Command> makeBatch(std::size_t i) {
    const uint64_t a=static_cast<uint64_t>(i)*10+1;
    return {
        {Kind::Submit,a,1,10000,20},       // rest sell
        {Kind::Submit,a+1,0,10000,5},      // buy crosses, remaining sell 15
        {Kind::Reduce,a,0,0,12},          // sell size 12
        {Kind::Amend,a,0,10001,12},       // reprice sell; loses priority
        {Kind::Submit,a+2,0,10001,4},     // buy crosses, remaining sell 8
        {Kind::Cancel,a,0,0,0},           // cancel remaining sell
        {Kind::Submit,a+3,0,9900,6},     // noncrossing buy
        {Kind::Cancel,a+3,0,0,0}
    };
}
std::vector<Trade> apply(OrderBook& book,const Command& command) {
    switch(command.kind) {
        case Kind::Submit:
            return book.addOrder({command.id,
                command.side==0?Side::BUY:Side::SELL,
                command.price_ticks/100.0,command.quantity,command.id});
        case Kind::Cancel:
            if(!book.cancelOrder(command.id)) throw std::runtime_error("baseline cancel failed");
            return {};
        case Kind::Reduce:
            if(!book.reduceOrder(command.id,command.quantity))
                throw std::runtime_error("baseline reduce failed");
            return {};
        case Kind::Amend:
            return book.amendOrder(command.id,command.price_ticks/100.0,command.quantity);
    }
    throw std::runtime_error("unknown kind");
}
Trial memoryTrial() {
    OrderBook book;
    Trial result;
    result.batch_us.reserve(kBatches);
    const auto wall=Clock::now();
    for(std::size_t i=0;i<kBatches;++i) {
        const auto batch=makeBatch(i);
        const auto begin=Clock::now();
        for(const auto& cmd:batch) result.record(apply(book,cmd));
        const auto end=Clock::now();
        result.batch_us.push_back(std::chrono::duration<double,std::micro>(end-begin).count());
    }
    result.wall_seconds=std::chrono::duration<double>(Clock::now()-wall).count();
    result.resting=book.restingOrderCount();
    return result;
}
Trial journalTrial() {
    TemporaryPath temp;
    Trial result;
    result.batch_us.reserve(kBatches);
    {
        loblog::framed::JournaledBatchOrderBook engine(temp.path);
        const auto wall=Clock::now();
        for(std::size_t i=0;i<kBatches;++i) {
            const auto batch=makeBatch(i);
            const auto begin=Clock::now();
            const auto trades=engine.executeBatch(batch);
            const auto end=Clock::now();
            result.record(trades);
            result.batch_us.push_back(std::chrono::duration<double,std::micro>(end-begin).count());
        }
        result.wall_seconds=std::chrono::duration<double>(Clock::now()-wall).count();
        result.resting=engine.book().restingOrderCount();
        if(engine.loggedCommands()!=kBatches*kCommandsPerBatch ||
           engine.committedBatches()!=kBatches)
            throw std::runtime_error("unexpected committed journal size");
    }
    // Verify that a new instance can reconstruct the exact expected counts.
    loblog::framed::JournaledBatchOrderBook reopened(temp.path);
    if(reopened.book().restingOrderCount()!=result.resting ||
       reopened.loggedCommands()!=kBatches*kCommandsPerBatch)
        throw std::runtime_error("recovery invariant failed");
    return result;
}
int main(){
    std::cout<<"Synthetic single-thread integrated engine benchmark: "
             <<kBatches<<" batches x "<<kCommandsPerBatch<<" commands.\n"
             <<"Commands/batch: submit, crossing submit, reduce, reprice amend, "
             <<"crossing submit, cancel, resting submit, cancel.\n"
             <<"In-memory is the non-durable baseline; journaled includes deep-copy "
             <<"preflight, framed append, one fsync/batch and active matching.\n"
             <<"Excludes process setup, restart/replay, network, client acknowledgements, "
             <<"risk checks and settlement from timed section.\n";
    for(int trial=1;trial<=3;++trial) {
        Trial a=memoryTrial();
        Trial b=journalTrial();
        if(a.fills!=b.fills || a.total_fill_quantity!=b.total_fill_quantity ||
           a.resting!=b.resting || a.resting!=0 ||
           a.fills!=2*kBatches || a.total_fill_quantity!=9*kBatches)
            throw std::runtime_error("durable and in-memory results mismatch");
        a.report("memory",trial);
        b.report("integrated_journal",trial);
    }
}
