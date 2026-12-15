#include "journaled_batch_order_book.h"
#include <gtest/gtest.h>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <unistd.h>
#include <vector>

namespace {
struct TempRetryLog {
    std::string path;
    TempRetryLog() {
        char p[]="/tmp/lob-retry-XXXXXX";
        const int fd=::mkstemp(p);
        if(fd<0) throw std::runtime_error("mkstemp");
        ::close(fd); path=p;
    }
    ~TempRetryLog() { ::unlink(path.c_str()); }
};
loblog::Command submit(uint64_t id,uint8_t side,int64_t ticks,int32_t qty){
    return {loblog::Kind::Submit,id,side,ticks,qty};
}
}
TEST(BatchRetry, SameSequenceAfterLostResponseReconstructsOriginalTradeReceipt) {
    TempRetryLog temp;
    const std::vector<loblog::Command> first{submit(1,1,10000,10)};
    const std::vector<loblog::Command> second{submit(2,0,10000,7)};
    {
        loblog::framed::JournaledBatchOrderBook engine(temp.path);
        auto ack=engine.executeBatchWithSequence(1,first);
        EXPECT_FALSE(ack.duplicate);
        EXPECT_EQ(ack.batch_sequence,1u);
        EXPECT_TRUE(ack.trades.empty());
        EXPECT_THROW(engine.executeBatchWithSequence(2,second,true),std::runtime_error);
        EXPECT_TRUE(engine.requiresRestart());
        EXPECT_EQ(engine.committedBatches(),2u);
        EXPECT_EQ(engine.book().restingQuantity(1).value(),10);
    }
    loblog::framed::JournaledBatchOrderBook recovered(temp.path);
    auto retry=recovered.executeBatchWithSequence(2,second);
    EXPECT_TRUE(retry.duplicate);
    EXPECT_EQ(retry.batch_sequence,2u);
    ASSERT_EQ(retry.trades.size(),1u);
    EXPECT_EQ(retry.trades[0].buy_order_id,2u);
    EXPECT_EQ(retry.trades[0].sell_order_id,1u);
    EXPECT_DOUBLE_EQ(retry.trades[0].price,100.0);
    EXPECT_EQ(retry.trades[0].quantity,7);
    EXPECT_EQ(recovered.loggedCommands(),2u);
    EXPECT_EQ(recovered.committedBatches(),2u);
    EXPECT_EQ(recovered.book().restingQuantity(1).value(),3);
    EXPECT_FALSE(recovered.book().restingQuantity(2).has_value());
    auto next=recovered.executeBatchWithSequence(3,{submit(3,0,9900,1)});
    EXPECT_FALSE(next.duplicate);
    EXPECT_EQ(recovered.committedBatches(),3u);
}

TEST(BatchRetry, RepeatedSuccessfulRequestDoesNotModifyBookOrJournal) {
    TempRetryLog temp;
    loblog::framed::JournaledBatchOrderBook engine(temp.path);
    const auto commands=std::vector<loblog::Command>{
        submit(1,1,10000,6),submit(2,0,10000,3)
    };
    const auto original=engine.executeBatchWithSequence(1,commands);
    ASSERT_EQ(original.trades.size(),1u);
    const auto repeated=engine.executeBatchWithSequence(1,commands);
    EXPECT_TRUE(repeated.duplicate);
    ASSERT_EQ(repeated.trades.size(),1u);
    EXPECT_EQ(repeated.trades[0].quantity,original.trades[0].quantity);
    EXPECT_EQ(repeated.trades[0].buy_order_id,original.trades[0].buy_order_id);
    EXPECT_EQ(engine.book().restingQuantity(1).value(),3);
    EXPECT_EQ(engine.committedBatches(),1u);
    EXPECT_EQ(engine.loggedCommands(),2u);
}

TEST(BatchRetry, ConflictGapAndZeroSequenceRejectedBeforeWrite) {
    TempRetryLog temp;
    loblog::framed::JournaledBatchOrderBook engine(temp.path);
    const auto first=std::vector<loblog::Command>{submit(1,1,10000,8)};
    EXPECT_THROW(engine.executeBatchWithSequence(0,first),std::invalid_argument);
    EXPECT_THROW(engine.executeBatchWithSequence(2,first),std::invalid_argument);
    engine.executeBatchWithSequence(1,first);
    EXPECT_THROW(engine.executeBatchWithSequence(1,{submit(1,1,10000,9)}),
                 std::invalid_argument);
    EXPECT_THROW(engine.executeBatchWithSequence(1,{}),std::invalid_argument);
    EXPECT_THROW(engine.executeBatchWithSequence(3,{submit(3,0,9900,2)}),
                 std::invalid_argument);
    EXPECT_EQ(engine.committedBatches(),1u);
    EXPECT_EQ(engine.loggedCommands(),1u);
    EXPECT_EQ(engine.book().restingQuantity(1).value(),8);
}

TEST(BatchRetry, RecoveryPreservesFillsAcrossMultipleBatchesAndLegacyAPI) {
    TempRetryLog temp;
    {
        loblog::framed::JournaledBatchOrderBook engine(temp.path);
        engine.executeBatch({submit(1,1,10000,10)}); // legacy API, sequence 1
        engine.executeBatchWithSequence(2,{submit(2,0,10000,4)});
        engine.executeBatchWithSequence(3,{submit(3,0,10000,2)});
    }
    loblog::framed::JournaledBatchOrderBook recovered(temp.path);
    auto a=recovered.executeBatchWithSequence(2,{submit(2,0,10000,4)});
    auto b=recovered.executeBatchWithSequence(3,{submit(3,0,10000,2)});
    EXPECT_TRUE(a.duplicate);
    EXPECT_TRUE(b.duplicate);
    ASSERT_EQ(a.trades.size(),1u);
    ASSERT_EQ(b.trades.size(),1u);
    EXPECT_EQ(a.trades[0].quantity,4);
    EXPECT_EQ(b.trades[0].quantity,2);
    EXPECT_EQ(recovered.book().restingQuantity(1).value(),4);
    EXPECT_EQ(recovered.committedBatches(),3u);
}
