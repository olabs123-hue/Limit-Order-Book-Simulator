#include "journaled_batch_order_book.h"
#include <gtest/gtest.h>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <stdexcept>
#include <string>
#include <unistd.h>
#include <vector>

namespace {
struct TempLog {
    std::string name;
    TempLog(){
        char path[]="/tmp/lob-trace-audit-XXXXXX";
        int fd=::mkstemp(path);
        if(fd<0) throw std::runtime_error("mkstemp");
        ::close(fd);
        name=path;
    }
    ~TempLog(){ ::unlink(name.c_str()); }
};
using loblog::Command;
using loblog::Kind;
uint64_t nextRandom(uint64_t& state) {
    state ^= state<<13;
    state ^= state>>7;
    state ^= state<<17;
    return state;
}
std::vector<Command> makeBatch(uint64_t& seed,uint64_t id) {
    const int64_t price=10000+static_cast<int64_t>(nextRandom(seed)%6);
    const int32_t sellQty=15+static_cast<int32_t>(nextRandom(seed)%8);
    const int32_t buyQty=2+static_cast<int32_t>(nextRandom(seed)%4);
    const int32_t newQty=6+static_cast<int32_t>(nextRandom(seed)%3);
    const int32_t secondBuy=2+static_cast<int32_t>(nextRandom(seed)%3);
    return {
        {Kind::Submit,id,1,price,sellQty},
        {Kind::Submit,id+1,0,price,buyQty},
        {Kind::Reduce,id,0,0,newQty},
        {Kind::Amend,id,0,price+1,newQty},
        {Kind::Submit,id+2,0,price+1,secondBuy},
        {Kind::Cancel,id,0,0,0},
        {Kind::Submit,id+3,0,9800,3},
        {Kind::Cancel,id+3,0,0,0}
    };
}
std::vector<Trade> applyBaseline(OrderBook& b,const std::vector<Command>& commands) {
    std::vector<Trade> trades;
    for(const auto& cmd:commands) {
        std::vector<Trade> fills;
        switch(cmd.kind) {
            case Kind::Submit:
                fills=b.addOrder({cmd.id,cmd.side==0?Side::BUY:Side::SELL,
                                  cmd.price_ticks/100.0,cmd.quantity,cmd.id});
                break;
            case Kind::Cancel:
                if(!b.cancelOrder(cmd.id)) throw std::runtime_error("bad cancel");
                break;
            case Kind::Reduce:
                if(!b.reduceOrder(cmd.id,cmd.quantity)) throw std::runtime_error("bad reduce");
                break;
            case Kind::Amend:
                fills=b.amendOrder(cmd.id,cmd.price_ticks/100.0,cmd.quantity);
                break;
        }
        trades.insert(trades.end(),fills.begin(),fills.end());
    }
    return trades;
}
void compareTrades(const std::vector<Trade>& a,const std::vector<Trade>& b) {
    ASSERT_EQ(a.size(),b.size());
    for(std::size_t i=0;i<a.size();++i) {
        EXPECT_EQ(a[i].buy_order_id,b[i].buy_order_id);
        EXPECT_EQ(a[i].sell_order_id,b[i].sell_order_id);
        EXPECT_DOUBLE_EQ(a[i].price,b[i].price);
        EXPECT_EQ(a[i].quantity,b[i].quantity);
    }
}
void compareResting(const OrderBook& a,const OrderBook& b) {
    auto x=a.restingOrders(),y=b.restingOrders();
    ASSERT_EQ(x.size(),y.size());
    for(std::size_t i=0;i<x.size();++i) {
        EXPECT_EQ(x[i].id,y[i].id);
        EXPECT_EQ(x[i].side,y[i].side);
        EXPECT_DOUBLE_EQ(x[i].price,y[i].price);
        EXPECT_EQ(x[i].quantity,y[i].quantity);
    }
}
}
TEST(IntegratedTraceAudit, DeterministicMixedBatchesMatchEveryFillThroughRestarts) {
    // Three independent bounded deterministic sequences. This is not a
    // production-scale/random-power-loss stress test.
    for(const uint64_t initialSeed : {uint64_t(17),uint64_t(2027),uint64_t(982451653)}) {
        SCOPED_TRACE(initialSeed);
        TempLog temp;
        OrderBook baseline;
        uint64_t rng=initialSeed;
        std::unique_ptr<loblog::framed::JournaledBatchOrderBook> integrated(
            new loblog::framed::JournaledBatchOrderBook(temp.name));
        for(uint64_t batchIndex=0;batchIndex<40;++batchIndex) {
            const uint64_t seq=batchIndex+1;
            const uint64_t firstId=(initialSeed%10000)*100000+seq*10+1;
            const auto commands=makeBatch(rng,firstId);
            const auto expected=applyBaseline(baseline,commands);
            const auto result=integrated->executeBatchWithSequence(seq,commands);
            EXPECT_FALSE(result.duplicate);
            EXPECT_EQ(result.batch_sequence,seq);
            compareTrades(result.trades,expected);
            compareResting(integrated->book(),baseline);
            EXPECT_EQ(integrated->loggedCommands(),seq*commands.size());
            EXPECT_EQ(integrated->committedBatches(),seq);
            if((seq%10)==0) {
                integrated.reset();
                integrated.reset(new loblog::framed::JournaledBatchOrderBook(temp.name));
                compareResting(integrated->book(),baseline);
                const auto duplicate=integrated->executeBatchWithSequence(seq,commands);
                EXPECT_TRUE(duplicate.duplicate);
                compareTrades(duplicate.trades,expected);
                EXPECT_EQ(integrated->committedBatches(),seq);
                EXPECT_EQ(integrated->loggedCommands(),seq*commands.size());
            }
        }
        EXPECT_EQ(baseline.restingOrderCount(),0u);
    }
}
