#include "durable_command_log.h"
#include "order_book.h"
#include <gtest/gtest.h>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <vector>
#include <string>

namespace {
struct TempPath {
    std::string name;
    TempPath() {
        char buf[]="/tmp/lob-journal-XXXXXX";
        const int fd=::mkstemp(buf);
        if(fd<0) throw std::runtime_error("mkstemp failed");
        ::close(fd); name=buf;
    }
    ~TempPath(){ ::unlink(name.c_str()); }
};
loblog::Command submit(uint64_t id, uint8_t side, int64_t ticks, int qty) {
    return {loblog::Kind::Submit,id,side,ticks,qty};
}
uint64_t fingerprint(const OrderBook& b) {
    uint64_t h=14695981039346656037ULL;
    for(const auto& o:b.restingOrders()){
        h^=o.id; h*=1099511628211ULL;
        h^=static_cast<uint64_t>(o.price*100+0.5); h*=1099511628211ULL;
        h^=static_cast<uint64_t>(o.quantity); h*=1099511628211ULL;
        h^=(o.side==Side::BUY?1u:2u); h*=1099511628211ULL;
    }
    return h;
}
std::vector<Trade> apply(OrderBook& book, const loblog::Command& cmd) {
    switch(cmd.kind) {
        case loblog::Kind::Submit:
            return book.addOrder({cmd.id,cmd.side==0?Side::BUY:Side::SELL,
                cmd.price_ticks/100.0,cmd.quantity,cmd.id});
        case loblog::Kind::Cancel: book.cancelOrder(cmd.id); return {};
        case loblog::Kind::Reduce: book.reduceOrder(cmd.id,cmd.quantity); return {};
        case loblog::Kind::Amend: return book.amendOrder(cmd.id,cmd.price_ticks/100.0,cmd.quantity);
    }
    throw std::invalid_argument("unexpected command");
}
}
TEST(DurableJournal, AppendReopenAndDeterministicReplay) {
    TempPath file;
    const std::vector<loblog::Command> commands{
        submit(1,1,10000,10), submit(2,1,10000,8),
        {loblog::Kind::Reduce,1,0,0,6},
        submit(3,0,10000,7),
        {loblog::Kind::Amend,2,0,10001,8},
        {loblog::Kind::Cancel,2,0,0,0},
        submit(4,0,9999,4),
    };
    {
        loblog::Journal journal(file.name);
        EXPECT_TRUE(journal.records().empty());
        for(const auto& c:commands) journal.append(c);
    }
    loblog::Journal recovered(file.name);
    ASSERT_EQ(recovered.records().size(),commands.size());
    OrderBook expected,actual;
    for(const auto& c:commands) apply(expected,c);
    for(const auto& c:recovered.records()) apply(actual,c);
    EXPECT_EQ(fingerprint(expected),fingerprint(actual));
    EXPECT_EQ(expected.restingOrderCount(),actual.restingOrderCount());
}
TEST(DurableJournal, RepairsOnlyIncompleteTail) {
    TempPath file;
    {
        loblog::Journal journal(file.name);
        journal.append(submit(1,0,9999,5));
        journal.append(submit(2,1,10001,6));
    }
    int fd=::open(file.name.c_str(),O_WRONLY|O_APPEND);
    ASSERT_GE(fd,0);
    const uint8_t partial[]={0x4c,0x4f,0x42};
    ASSERT_EQ(::write(fd,partial,sizeof(partial)),static_cast<ssize_t>(sizeof(partial)));
    ::close(fd);
    {
        loblog::Journal journal(file.name);
        ASSERT_EQ(journal.records().size(),2u);
        journal.append({loblog::Kind::Cancel,1,0,0,0});
    }
    struct stat st{};
    ASSERT_EQ(::stat(file.name.c_str(),&st),0);
    EXPECT_EQ(st.st_size,static_cast<off_t>(3*loblog::kRecordSize));
}
TEST(DurableJournal, RejectsCorruptedCompleteRecord) {
    TempPath file;
    {
        loblog::Journal journal(file.name);
        journal.append(submit(1,0,9999,5));
    }
    int fd=::open(file.name.c_str(),O_RDWR);
    ASSERT_GE(fd,0);
    const uint8_t flip=0xff;
    ASSERT_EQ(::pwrite(fd,&flip,1,20),1);
    ::close(fd);
    EXPECT_THROW(loblog::Journal journal(file.name),std::runtime_error);
}
TEST(DurableJournal, RejectsInvalidCommandsBeforeWriting) {
    TempPath file;
    loblog::Journal journal(file.name);
    EXPECT_THROW(journal.append(submit(1,0,10000,0)),std::invalid_argument);
    EXPECT_THROW(journal.append(submit(0,0,10000,3)),std::invalid_argument);
    EXPECT_THROW(journal.append({loblog::Kind::Amend,1,0,0,2}),std::invalid_argument);
    EXPECT_TRUE(journal.records().empty());
}


TEST(DurableJournalBatch, GroupAppendReopensInOriginalOrder) {
    TempPath file;
    const std::vector<loblog::Command> batch{
        submit(1,0,9900,10), submit(2,1,10100,6),
        submit(3,0,9800,2), submit(4,1,10200,5)
    };
    {
        loblog::Journal journal(file.name);
        journal.appendBatch(batch);
        EXPECT_EQ(journal.records().size(),4u);
        journal.append(submit(5,0,9700,4));
    }
    loblog::Journal reopened(file.name);
    ASSERT_EQ(reopened.records().size(),5u);
    for(std::size_t i=0;i<batch.size();++i) {
        EXPECT_EQ(reopened.records()[i].id,batch[i].id);
        EXPECT_EQ(reopened.records()[i].price_ticks,batch[i].price_ticks);
        EXPECT_EQ(reopened.records()[i].quantity,batch[i].quantity);
    }
    EXPECT_EQ(reopened.records()[4].id,5u);
}

TEST(DurableJournalBatch, RejectsEntireInvalidBatchBeforeWriting) {
    TempPath file;
    loblog::Journal journal(file.name);
    const std::vector<loblog::Command> invalid{
        submit(1,0,9900,10), submit(2,1,10100,0)
    };
    EXPECT_THROW(journal.appendBatch(invalid),std::invalid_argument);
    EXPECT_TRUE(journal.records().empty());
    EXPECT_EQ(journal.records().size(),0u);
    journal.appendBatch({submit(3,0,9900,3)});
    EXPECT_EQ(journal.records().size(),1u);
}

TEST(DurableJournalBatch, EmptyBatchIsNoOp) {
    TempPath file;
    loblog::Journal journal(file.name);
    journal.appendBatch({});
    EXPECT_TRUE(journal.records().empty());
}

TEST(DurableJournalBatch, TruncatedBatchTailReplaysOnlyCompleteRecords) {
    TempPath file;
    {
        loblog::Journal journal(file.name);
        journal.appendBatch({
            submit(1,0,9900,3),submit(2,1,10100,4),submit(3,0,9900,5)
        });
    }
    ASSERT_EQ(::truncate(file.name.c_str(),static_cast<off_t>(2*loblog::kRecordSize+7)),0);
    loblog::Journal recovered(file.name);
    ASSERT_EQ(recovered.records().size(),2u);
    EXPECT_EQ(recovered.records()[0].id,1u);
    EXPECT_EQ(recovered.records()[1].id,2u);
    // Group fsync is not crash-atomic: complete records can be recovered even
    // when other records from their original group are missing.
}
