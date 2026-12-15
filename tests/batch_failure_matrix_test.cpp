#include "committed_batch_journal.h"
#include <gtest/gtest.h>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <stdexcept>
#include <string>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace {
struct TempJournal {
    std::string path;
    TempJournal() {
        char name[]="/tmp/lob-failmatrix-XXXXXX";
        int fd=::mkstemp(name);
        if(fd<0) throw std::runtime_error("mkstemp failed");
        ::close(fd); path=name;
    }
    ~TempJournal() { ::unlink(path.c_str()); }
};
loblog::Command submit(uint64_t id) {
    return {loblog::Kind::Submit,id,0,9900,10};
}
off_t sizeOf(const std::string& path) {
    struct stat st{};
    if(::stat(path.c_str(),&st)!=0) throw std::runtime_error("stat failed");
    return st.st_size;
}
void flipByte(const std::string& path,off_t at) {
    int fd=::open(path.c_str(),O_RDWR);
    if(fd<0) throw std::runtime_error("open failed");
    uint8_t byte=0;
    if(::pread(fd,&byte,1,at)!=1) {::close(fd);throw std::runtime_error("pread failed");}
    byte ^= 0x40u;
    if(::pwrite(fd,&byte,1,at)!=1) {::close(fd);throw std::runtime_error("pwrite failed");}
    ::close(fd);
}
constexpr off_t oneRecordFrame=static_cast<off_t>(
    2*loblog::framed::kFrameSize+loblog::kRecordSize);
constexpr off_t twoRecordFrame=static_cast<off_t>(
    2*loblog::framed::kFrameSize+2*loblog::kRecordSize);
}

TEST(BatchFailureMatrix, AllIncompleteSecondFramePrefixesRollbackToLastCommit) {
    // Simulate interruption at every byte boundary, including partial BEGIN,
    // inner command data, CRC and COMMIT. This manipulates a previously valid
    // file; it is NOT a physical power-loss or reordered-write simulation.
    for(off_t kept=0;kept<twoRecordFrame;++kept) {
        SCOPED_TRACE(kept);
        TempJournal tmp;
        {
            loblog::framed::CommittedBatchJournal writer(tmp.path);
            writer.appendCommitted({submit(1)});
            writer.appendCommitted({submit(2),submit(3)});
        }
        ASSERT_EQ(sizeOf(tmp.path),oneRecordFrame+twoRecordFrame);
        ASSERT_EQ(::truncate(tmp.path.c_str(),oneRecordFrame+kept),0);
        {
            loblog::framed::CommittedBatchJournal recovered(tmp.path);
            ASSERT_EQ(recovered.committedBatches(),1u);
            ASSERT_EQ(recovered.records().size(),1u);
            EXPECT_EQ(recovered.records()[0].id,1u);
            EXPECT_EQ(sizeOf(tmp.path),oneRecordFrame);
            recovered.appendCommitted({submit(4)});
            EXPECT_EQ(recovered.committedBatches(),2u);
        }
        loblog::framed::CommittedBatchJournal reopened(tmp.path);
        ASSERT_EQ(reopened.records().size(),2u);
        EXPECT_EQ(reopened.records()[0].id,1u);
        EXPECT_EQ(reopened.records()[1].id,4u);
    }
}

TEST(BatchFailureMatrix, EntireValidSecondFrameSurvivesReopen) {
    TempJournal tmp;
    {
        loblog::framed::CommittedBatchJournal writer(tmp.path);
        writer.appendCommitted({submit(1)});
        writer.appendCommitted({submit(2),submit(3)});
    }
    loblog::framed::CommittedBatchJournal recovered(tmp.path);
    ASSERT_EQ(recovered.records().size(),3u);
    EXPECT_EQ(recovered.committedBatches(),2u);
    EXPECT_EQ(recovered.records()[2].id,3u);
}

TEST(BatchFailureMatrix, FullySizedCorruptedFramesFailClosed) {
    // Fully sized frames with incorrect header, command, footer or CRC must
    // NOT silently be truncated as if they were torn/incomplete writes.
    for(const off_t relative : {off_t(0),off_t(4),off_t(8),off_t(20),
        off_t(24),off_t(47),off_t(56),off_t(87),
        off_t(88),off_t(92),off_t(96),off_t(108)}) {
        SCOPED_TRACE(relative);
        TempJournal tmp;
        {
            loblog::framed::CommittedBatchJournal writer(tmp.path);
            writer.appendCommitted({submit(1)});
            writer.appendCommitted({submit(2),submit(3)});
        }
        const auto before=sizeOf(tmp.path);
        flipByte(tmp.path,oneRecordFrame+relative);
        EXPECT_THROW(loblog::framed::CommittedBatchJournal recovered(tmp.path),
                     std::runtime_error);
        EXPECT_EQ(sizeOf(tmp.path),before);
    }
}

TEST(BatchFailureMatrix, ASecondProcessCannotOpenWhileFirstHoldsLock) {
    TempJournal tmp;
    loblog::framed::CommittedBatchJournal owner(tmp.path);
    const pid_t child=::fork();
    ASSERT_GE(child,0);
    if(child==0) {
        try {
            loblog::framed::CommittedBatchJournal second(tmp.path);
            ::_exit(41); // incorrectly permitted another cooperating writer
        } catch(const std::runtime_error&) {
            ::_exit(0);
        } catch(...) {
            ::_exit(42);
        }
    }
    int status=0;
    ASSERT_EQ(::waitpid(child,&status,0),child);
    ASSERT_TRUE(WIFEXITED(status));
    EXPECT_EQ(WEXITSTATUS(status),0);
}
