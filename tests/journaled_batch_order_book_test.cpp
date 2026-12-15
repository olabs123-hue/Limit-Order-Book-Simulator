#include "journaled_batch_order_book.h"
#include <gtest/gtest.h>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace {
struct TemporaryLog {
    std::string path;
    TemporaryLog() {
        char filename[]="/tmp/lob-batch-engine-XXXXXX";
        const int fd=::mkstemp(filename);
        if(fd<0) throw std::runtime_error("mkstemp failed");
        ::close(fd); path=filename;
    }
    ~TemporaryLog() { ::unlink(path.c_str()); }
};
loblog::Command submit(uint64_t id,uint8_t side,int64_t ticks,int32_t qty) {
    return {loblog::Kind::Submit,id,side,ticks,qty};
}
void sameState(const std::vector<Order>& a,const std::vector<Order>& b) {
    ASSERT_EQ(a.size(),b.size());
    for(std::size_t i=0;i<a.size();++i) {
        EXPECT_EQ(a[i].id,b[i].id);
        EXPECT_EQ(a[i].side,b[i].side);
        EXPECT_DOUBLE_EQ(a[i].price,b[i].price);
        EXPECT_EQ(a[i].quantity,b[i].quantity);
    }
}
}
TEST(JournaledBatch, TwoCommittedBatchesReplayExactBookState) {
    TemporaryLog path;
    std::vector<Order> snapshot;
    {
        loblog::framed::JournaledBatchOrderBook engine(path.path);
        auto trades=engine.executeBatch({
            submit(1,1,10000,12),submit(2,1,10100,5),
            submit(3,0,10000,7)
        });
        ASSERT_EQ(trades.size(),1u);
        EXPECT_EQ(trades[0].sell_order_id,1u);
        EXPECT_EQ(trades[0].quantity,7);
        engine.executeBatch({
            {loblog::Kind::Reduce,1,0,0,4},
            {loblog::Kind::Amend,2,0,10050,5},
            submit(4,0,9900,10)
        });
        EXPECT_EQ(engine.loggedCommands(),6u);
        EXPECT_EQ(engine.committedBatches(),2u);
        snapshot=engine.book().restingOrders();
    }
    loblog::framed::JournaledBatchOrderBook recovered(path.path);
    EXPECT_EQ(recovered.loggedCommands(),6u);
    EXPECT_EQ(recovered.committedBatches(),2u);
    sameState(recovered.book().restingOrders(),snapshot);
}
TEST(JournaledBatch, InvalidLateCommandRejectsEntireBatchWithoutLogWrite) {
    TemporaryLog path;
    loblog::framed::JournaledBatchOrderBook engine(path.path);
    engine.executeBatch({submit(1,1,10000,10)});
    EXPECT_THROW(engine.executeBatch({
        submit(2,0,9900,5),submit(2,1,10100,3)
    }),std::invalid_argument);
    EXPECT_THROW(engine.executeBatch({
        submit(3,0,9900,3),{loblog::Kind::Cancel,999,0,0,0}
    }),std::invalid_argument);
    EXPECT_EQ(engine.loggedCommands(),1u);
    EXPECT_EQ(engine.committedBatches(),1u);
    EXPECT_FALSE(engine.requiresRestart());
    EXPECT_EQ(engine.book().restingOrderCount(),1u);
}
TEST(JournaledBatch, CommandWithinBatchMayCancelEarlierNewOrder) {
    TemporaryLog path;
    loblog::framed::JournaledBatchOrderBook engine(path.path);
    engine.executeBatch({
        submit(1,0,9900,10),
        {loblog::Kind::Reduce,1,0,0,4},
        {loblog::Kind::Cancel,1,0,0,0}
    });
    EXPECT_EQ(engine.book().restingOrderCount(),0u);
    EXPECT_EQ(engine.committedBatches(),1u);
    EXPECT_EQ(engine.loggedCommands(),3u);
    EXPECT_THROW(engine.executeBatch({submit(1,0,9900,2)}),std::invalid_argument);
}
TEST(JournaledBatch, CrashAfterBatchFsyncRecoversAllCommands) {
    TemporaryLog path;
    {
        loblog::framed::JournaledBatchOrderBook engine(path.path);
        engine.executeBatch({submit(1,1,10000,10)});
        EXPECT_THROW(engine.executeBatch({submit(2,0,10000,7)},true),std::runtime_error);
        EXPECT_TRUE(engine.requiresRestart());
        EXPECT_EQ(engine.book().restingOrders()[0].quantity,10);
        EXPECT_THROW(engine.executeBatch({submit(3,0,10000,2)}),std::runtime_error);
    }
    loblog::framed::JournaledBatchOrderBook recovered(path.path);
    EXPECT_EQ(recovered.committedBatches(),2u);
    EXPECT_EQ(recovered.loggedCommands(),2u);
    const auto rest=recovered.book().restingOrders();
    ASSERT_EQ(rest.size(),1u);
    EXPECT_EQ(rest[0].id,1u);
    EXPECT_EQ(rest[0].quantity,3);
    EXPECT_THROW(recovered.executeBatch({submit(2,0,10000,7)}),std::invalid_argument);
}
TEST(JournaledBatch, AbruptChildExitAfterFsyncReplaysCommittedBatch) {
    TemporaryLog path;
    const pid_t pid=::fork();
    ASSERT_GE(pid,0);
    if(pid==0) {
        try {
            loblog::framed::JournaledBatchOrderBook engine(path.path);
            engine.executeBatch({submit(1,1,10000,10)});
            engine.executeBatch({submit(2,0,10000,6)},true);
            ::_exit(99);
        } catch(const std::runtime_error&) {
            ::_exit(0);
        } catch(...) {
            ::_exit(98);
        }
    }
    int status=0;
    ASSERT_EQ(::waitpid(pid,&status,0),pid);
    ASSERT_TRUE(WIFEXITED(status));
    ASSERT_EQ(WEXITSTATUS(status),0);
    loblog::framed::JournaledBatchOrderBook recovered(path.path);
    EXPECT_EQ(recovered.committedBatches(),2u);
    ASSERT_EQ(recovered.book().restingOrders().size(),1u);
    EXPECT_EQ(recovered.book().restingOrders()[0].quantity,4);
}


TEST(JournaledBatch, ClonePreflightPreservesOriginalOnInvalidLateAmend) {
    TemporaryLog path;
    loblog::framed::JournaledBatchOrderBook engine(path.path);
    engine.executeBatch({submit(1,1,10000,8),submit(2,1,10000,5)});
    const auto before=engine.book().restingOrders();
    ASSERT_EQ(before.size(),2u);
    EXPECT_THROW(engine.executeBatch({
        {loblog::Kind::Reduce,1,0,0,3},
        {loblog::Kind::Amend,2,0,10001,0}
    }),std::invalid_argument);
    EXPECT_EQ(engine.loggedCommands(),2u);
    EXPECT_EQ(engine.committedBatches(),1u);
    sameState(engine.book().restingOrders(),before);
    EXPECT_FALSE(engine.requiresRestart());

    // Valid next batch still follows original FIFO and remaining quantity.
    const auto fills=engine.executeBatch({submit(3,0,10000,10)});
    ASSERT_EQ(fills.size(),2u);
    EXPECT_EQ(fills[0].sell_order_id,1u);
    EXPECT_EQ(fills[0].quantity,8);
    EXPECT_EQ(fills[1].sell_order_id,2u);
    EXPECT_EQ(fills[1].quantity,2);
}

TEST(JournaledBatch, PreflightAfterLongHistoryPreservesLifetimeIdUniqueness) {
    TemporaryLog path;
    loblog::framed::JournaledBatchOrderBook engine(path.path);
    for(uint64_t id=1;id<=100;++id) {
        engine.executeBatch({
            submit(id,0,9900,2),
            {loblog::Kind::Cancel,id,0,0,0}
        });
    }
    EXPECT_EQ(engine.loggedCommands(),200u);
    EXPECT_EQ(engine.book().restingOrderCount(),0u);
    EXPECT_THROW(engine.executeBatch({submit(1,0,9900,2)}),std::invalid_argument);
    EXPECT_EQ(engine.loggedCommands(),200u);
    engine.executeBatch({submit(101,1,10100,7)});
    EXPECT_EQ(engine.book().restingQuantity(101).value(),7);
}
