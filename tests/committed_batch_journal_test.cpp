#include "committed_batch_journal.h"
#include "order_book.h"
#include <gtest/gtest.h>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <fcntl.h>
#include <stdexcept>
#include <string>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace {
struct TemporaryPath {
    std::string path;
    TemporaryPath(){
        char name[]="/tmp/lob-framed-XXXXXX";
        const int fd=::mkstemp(name);
        if(fd<0) throw std::runtime_error("mkstemp");
        ::close(fd); path=name;
    }
    ~TemporaryPath(){ ::unlink(path.c_str()); }
};
loblog::Command submit(uint64_t id,uint8_t side,int64_t price,int qty){
    return {loblog::Kind::Submit,id,side,price,qty};
}
std::vector<Order> replay(const std::vector<loblog::Command>& records){
    OrderBook book;
    for(const auto& c:records) {
        if(c.kind==loblog::Kind::Submit)
            book.addOrder({c.id,c.side==0?Side::BUY:Side::SELL,c.price_ticks/100.0,c.quantity,c.id});
        else if(c.kind==loblog::Kind::Cancel)
            book.cancelOrder(c.id);
        else if(c.kind==loblog::Kind::Reduce)
            book.reduceOrder(c.id,c.quantity);
        else
            book.amendOrder(c.id,c.price_ticks/100.0,c.quantity);
    }
    return book.restingOrders();
}
}
TEST(CommittedBatch, ReopenReplaysCompleteBatchesInOrder) {
    TemporaryPath file;
    std::vector<Order> original;
    {
        loblog::framed::CommittedBatchJournal journal(file.path);
        journal.appendCommitted({submit(1,1,10000,12),submit(2,0,10000,7)});
        journal.appendCommitted({submit(3,0,9900,5),{loblog::Kind::Cancel,3,0,0,0}});
        EXPECT_EQ(journal.committedBatches(),2u);
        EXPECT_EQ(journal.records().size(),4u);
        original=replay(journal.records());
    }
    loblog::framed::CommittedBatchJournal recovered(file.path);
    EXPECT_EQ(recovered.committedBatches(),2u);
    ASSERT_EQ(recovered.records().size(),4u);
    auto after=replay(recovered.records());
    ASSERT_EQ(after.size(),original.size());
    for(size_t i=0;i<after.size();++i){
        EXPECT_EQ(after[i].id,original[i].id);
        EXPECT_EQ(after[i].quantity,original[i].quantity);
        EXPECT_DOUBLE_EQ(after[i].price,original[i].price);
    }
}
TEST(CommittedBatch, IncompleteFooterIsDiscardedWithEntireBatch) {
    TemporaryPath file;
    const off_t full=static_cast<off_t>(loblog::framed::kFrameSize+loblog::kRecordSize+loblog::framed::kFrameSize);
    {
        loblog::framed::CommittedBatchJournal journal(file.path);
        journal.appendCommitted({submit(1,0,9900,5)});
        journal.appendCommitted({submit(2,1,10100,6)});
    }
    // Truncate 7 bytes from second commit footer: second batch is uncommitted.
    ASSERT_EQ(::truncate(file.path.c_str(),2*full-7),0);
    loblog::framed::CommittedBatchJournal recovered(file.path);
    ASSERT_EQ(recovered.records().size(),1u);
    EXPECT_EQ(recovered.records()[0].id,1u);
    EXPECT_EQ(recovered.committedBatches(),1u);
    struct stat st{};
    ASSERT_EQ(::stat(file.path.c_str(),&st),0);
    EXPECT_EQ(st.st_size,full);
}
TEST(CommittedBatch, FullCorruptBatchFailsClosed) {
    TemporaryPath file;
    {
        loblog::framed::CommittedBatchJournal journal(file.path);
        journal.appendCommitted({submit(1,0,9900,5)});
    }
    int fd=::open(file.path.c_str(),O_RDWR);
    ASSERT_GE(fd,0);
    const uint8_t altered=0xff;
    ASSERT_EQ(::pwrite(fd,&altered,1,25),1); // payload checksum mismatch
    ::close(fd);
    EXPECT_THROW(loblog::framed::CommittedBatchJournal bad(file.path),std::runtime_error);
}
TEST(CommittedBatch, InvalidLaterCommandNeverStartsAWrite) {
    TemporaryPath file;
    loblog::framed::CommittedBatchJournal journal(file.path);
    EXPECT_THROW(journal.appendCommitted({submit(1,0,9900,5),submit(2,1,10100,0)}),std::invalid_argument);
    EXPECT_TRUE(journal.records().empty());
    EXPECT_EQ(journal.committedBatches(),0u);
    journal.appendCommitted({submit(3,0,9950,5)});
    EXPECT_EQ(journal.records().size(),1u);
}
TEST(CommittedBatch, ConcurrentWriterIsRejected) {
    TemporaryPath file;
    loblog::framed::CommittedBatchJournal journal(file.path);
    EXPECT_THROW(loblog::framed::CommittedBatchJournal second(file.path),std::runtime_error);
}
TEST(CommittedBatch, TruncatedHeaderIsDiscarded) {
    TemporaryPath file;
    {
        loblog::framed::CommittedBatchJournal journal(file.path);
        journal.appendCommitted({submit(1,1,10100,2)});
    }
    int fd=::open(file.path.c_str(),O_WRONLY|O_APPEND);
    ASSERT_GE(fd,0);
    const uint8_t partial[]={0x4c,0x42,0x48};
    ASSERT_EQ(::write(fd,partial,sizeof(partial)),static_cast<ssize_t>(sizeof(partial)));
    ::close(fd);
    loblog::framed::CommittedBatchJournal recovered(file.path);
    ASSERT_EQ(recovered.records().size(),1u);
}
