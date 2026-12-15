#include "journaled_order_book.h"
#include <gtest/gtest.h>
#include <cstdlib>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <unistd.h>
#include <sys/wait.h>

namespace {
struct TemporaryJournal {
    std::string path;
    TemporaryJournal() {
        char p[]="/tmp/lob-executor-XXXXXX";
        const int fd=::mkstemp(p);
        if(fd<0) throw std::runtime_error("mkstemp failed");
        ::close(fd); path=p;
    }
    ~TemporaryJournal(){ ::unlink(path.c_str()); }
};
loblog::Command buy(uint64_t id,int64_t price,int quantity) {
    return {loblog::Kind::Submit,id,0,price,quantity};
}
loblog::Command sell(uint64_t id,int64_t price,int quantity) {
    return {loblog::Kind::Submit,id,1,price,quantity};
}
} // namespace

TEST(JournalExecutor, ReplayRestoresSameRestingOrdersAndTradeEffects) {
    TemporaryJournal tmp;
    std::vector<Order> before;
    {
        loblog::JournaledOrderBook executor(tmp.path);
        executor.execute(sell(1,10000,10));
        executor.execute(sell(2,10100,4));
        const auto fills=executor.execute(buy(3,10000,6));
        ASSERT_EQ(fills.size(),1u);
        EXPECT_EQ(fills.front().sell_order_id,1u);
        EXPECT_EQ(fills.front().quantity,6);
        executor.execute({loblog::Kind::Reduce,1,0,0,2});
        executor.execute({loblog::Kind::Amend,2,0,10050,4});
        before=executor.book().restingOrders();
        EXPECT_EQ(executor.loggedCommands(),5u);
    }
    loblog::JournaledOrderBook restored(tmp.path);
    const auto after=restored.book().restingOrders();
    ASSERT_EQ(after.size(),before.size());
    for(std::size_t i=0;i<after.size();++i){
        EXPECT_EQ(after[i].id,before[i].id);
        EXPECT_EQ(after[i].side,before[i].side);
        EXPECT_DOUBLE_EQ(after[i].price,before[i].price);
        EXPECT_EQ(after[i].quantity,before[i].quantity);
    }
    EXPECT_EQ(restored.loggedCommands(),5u);
    EXPECT_FALSE(restored.requiresRestart());
}

TEST(JournalExecutor, CrashAfterFsyncReplaysPendingCommandExactlyOnce) {
    TemporaryJournal tmp;
    {
        loblog::JournaledOrderBook executor(tmp.path);
        executor.execute(sell(1,10000,10));
        EXPECT_THROW(executor.execute(buy(2,10000,7),true),std::runtime_error);
        EXPECT_TRUE(executor.requiresRestart());
        EXPECT_THROW(executor.execute(buy(3,10000,3)),std::runtime_error);
        EXPECT_EQ(executor.book().restingOrderCount(),1u);
    }
    loblog::JournaledOrderBook recovered(tmp.path);
    EXPECT_EQ(recovered.loggedCommands(),2u);
    const auto remaining=recovered.book().restingOrders();
    ASSERT_EQ(remaining.size(),1u);
    EXPECT_EQ(remaining[0].id,1u);
    EXPECT_EQ(remaining[0].quantity,3);
    EXPECT_THROW(recovered.execute(buy(2,10000,7)),std::invalid_argument);
    EXPECT_EQ(recovered.loggedCommands(),2u);
}

TEST(JournalExecutor, RejectedCommandsNeverTouchLog) {
    TemporaryJournal tmp;
    loblog::JournaledOrderBook executor(tmp.path);
    executor.execute(sell(1,10000,10));
    EXPECT_THROW(executor.execute(sell(1,10000,4)),std::invalid_argument);
    EXPECT_THROW(executor.execute({loblog::Kind::Cancel,999,0,0,0}),std::invalid_argument);
    EXPECT_THROW(executor.execute({loblog::Kind::Reduce,1,0,0,10}),std::invalid_argument);
    EXPECT_THROW(executor.execute({loblog::Kind::Amend,1,0,0,5}),std::invalid_argument);
    EXPECT_EQ(executor.loggedCommands(),1u);
    EXPECT_FALSE(executor.requiresRestart());
    const auto fills=executor.execute(buy(2,10000,10));
    ASSERT_EQ(fills.size(),1u);
    EXPECT_EQ(fills[0].quantity,10);
}

TEST(JournalExecutor, ReopeningThenAppendingPreservesHistoricalOrderIds) {
    TemporaryJournal tmp;
    {
        loblog::JournaledOrderBook executor(tmp.path);
        executor.execute(sell(1,10000,3));
        executor.execute(buy(2,10000,3)); // both IDs fully filled
    }
    loblog::JournaledOrderBook recovered(tmp.path);
    EXPECT_THROW(recovered.execute(buy(1,10100,3)),std::invalid_argument);
    EXPECT_EQ(recovered.loggedCommands(),2u);
    recovered.execute(buy(3,9900,5));
    EXPECT_EQ(recovered.loggedCommands(),3u);
}


TEST(JournalExecutor, AbruptChildExitAfterFsyncIsRecoveredByFreshProcess) {
    TemporaryJournal tmp;
    const pid_t pid=::fork();
    ASSERT_GE(pid,0);
    if(pid==0) {
        try {
            loblog::JournaledOrderBook executor(tmp.path);
            executor.execute(sell(10,10000,9));
            // This deliberately simulates a terminated process immediately
            // after the accepted append's fsync, before matching applies it.
            executor.execute(buy(11,10000,5),true);
            ::_exit(99); // should never reach
        } catch (const std::runtime_error&) {
            ::_exit(0); // no destructors or graceful application shutdown
        } catch (...) {
            ::_exit(98);
        }
    }
    int status=0;
    ASSERT_EQ(::waitpid(pid,&status,0),pid);
    ASSERT_TRUE(WIFEXITED(status));
    ASSERT_EQ(WEXITSTATUS(status),0);
    loblog::JournaledOrderBook recovered(tmp.path);
    EXPECT_EQ(recovered.loggedCommands(),2u);
    const auto orders=recovered.book().restingOrders();
    ASSERT_EQ(orders.size(),1u);
    EXPECT_EQ(orders[0].id,10u);
    EXPECT_EQ(orders[0].quantity,4);
}
