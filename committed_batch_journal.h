#pragma once
// Experimental POSIX single-writer batch framing. Separate format from LOB1.
// A batch is visible on replay only with a complete valid commit footer.
// Single writer is enforced using a non-blocking flock (Linux/macOS).
#include "durable_command_log.h"
#include <array>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <limits>
#include <stdexcept>
#include <string>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include <vector>

namespace loblog {
namespace framed {
constexpr uint32_t kBegin = 0x3248424Cu; // "LBH2" little endian
constexpr uint32_t kCommit = 0x3243424Cu; // "LBC2" little endian
constexpr std::size_t kFrameSize = 24;
constexpr std::size_t kMaxBatch = 4096;

inline std::array<uint8_t,kFrameSize> marker(uint32_t magic, uint64_t sequence,
                                              uint32_t count, uint32_t crc) {
    std::array<uint8_t,kFrameSize> data{};
    put32(data.data(), magic);
    put32(data.data()+4, 2u);
    put64(data.data()+8, sequence);
    put32(data.data()+16, count);
    put32(data.data()+20, crc);
    return data;
}
inline void writeAll(int fd,const uint8_t* data,std::size_t n) {
    std::size_t used=0;
    while(used<n) {
        const ssize_t k=::write(fd,data+used,n-used);
        if(k<0 && errno==EINTR) continue;
        if(k<=0) throwErrno("write framed batch");
        used+=static_cast<std::size_t>(k);
    }
}
inline void readExact(int fd,off_t offset,uint8_t* data,std::size_t n) {
    std::size_t used=0;
    while(used<n) {
        const ssize_t k=::pread(fd,data+used,n-used,offset+static_cast<off_t>(used));
        if(k<0 && errno==EINTR) continue;
        if(k<=0) throwErrno("read framed batch");
        used+=static_cast<std::size_t>(k);
    }
}
class CommittedBatchJournal {
public:
    explicit CommittedBatchJournal(const std::string& path) {
        fd_=::open(path.c_str(),O_RDWR|O_CREAT|O_CLOEXEC,0600);
        if(fd_<0) throwErrno("open committed batch journal");
        try {
            if(::flock(fd_,LOCK_EX|LOCK_NB)<0) throwErrno("exclusive journal lock");
            loadAndRepair();
        } catch(...) { ::close(fd_); fd_=-1; throw; }
    }
    ~CommittedBatchJournal() { if(fd_>=0) ::close(fd_); }
    CommittedBatchJournal(const CommittedBatchJournal&)=delete;
    CommittedBatchJournal& operator=(const CommittedBatchJournal&)=delete;
    const std::vector<Command>& records() const { return commands_; }
    uint64_t committedBatches() const { return sequence_; }
    const std::vector<Command>& batchAt(uint64_t sequence) const {
        if(sequence==0 || sequence>sequence_) throw std::out_of_range("unknown batch sequence");
        return batches_.at(static_cast<std::size_t>(sequence-1));
    }

    void appendCommitted(const std::vector<Command>& commands) {
        if(poisoned_) throw std::runtime_error("journal requires recovery after failure");
        if(commands.empty() || commands.size()>kMaxBatch)
            throw std::invalid_argument("batch must contain 1 to 4096 commands");
        if(sequence_==std::numeric_limits<uint64_t>::max())
            throw std::overflow_error("batch sequence exhausted");
        std::vector<uint8_t> payload;
        payload.reserve(commands.size()*kRecordSize);
        for(const auto& command:commands) {
            const auto r=encode(command); // validate ALL commands before I/O
            payload.insert(payload.end(),r.begin(),r.end());
        }
        std::vector<Command> staged(commands);
        commands_.reserve(commands_.size()+commands.size());
        batches_.reserve(batches_.size()+1);
        const uint32_t crc=crc32(payload.data(),payload.size());
        const uint64_t seq=sequence_+1;
        const auto header=marker(kBegin,seq,static_cast<uint32_t>(commands.size()),crc);
        const auto footer=marker(kCommit,seq,static_cast<uint32_t>(commands.size()),crc);
        try {
            if(::lseek(fd_,0,SEEK_END)<0) throwErrno("seek batch end");
            writeAll(fd_,header.data(),header.size());
            writeAll(fd_,payload.data(),payload.size());
            writeAll(fd_,footer.data(),footer.size());
            if(::fsync(fd_)<0) throwErrno("fsync committed batch");
        } catch(...) {
            poisoned_=true;
            throw;
        }
        commands_.insert(commands_.end(),staged.begin(),staged.end());
        batches_.push_back(std::move(staged));
        sequence_=seq;
    }
private:
    void loadAndRepair() {
        const off_t size=::lseek(fd_,0,SEEK_END);
        if(size<0) throwErrno("stat batch journal");
        off_t offset=0;
        while(offset<size) {
            const off_t start=offset;
            if(size-offset<static_cast<off_t>(kFrameSize)) break; // incomplete frame
            std::array<uint8_t,kFrameSize> header{};
            readExact(fd_,offset,header.data(),header.size());
            if(get32(header.data())!=kBegin || get32(header.data()+4)!=2u)
                throw std::runtime_error("invalid complete batch header");
            const uint64_t seq=get64(header.data()+8);
            const uint32_t n=get32(header.data()+16);
            const uint32_t crc=get32(header.data()+20);
            if(seq!=sequence_+1 || n==0 || n>kMaxBatch)
                throw std::runtime_error("invalid batch sequence/count");
            const off_t bodyBytes=static_cast<off_t>(n)*kRecordSize;
            const off_t total=static_cast<off_t>(kFrameSize)+bodyBytes+kFrameSize;
            if(size-start<total) break; // incomplete batch is not committed
            std::vector<uint8_t> body(static_cast<std::size_t>(bodyBytes));
            readExact(fd_,start+kFrameSize,body.data(),body.size());
            std::array<uint8_t,kFrameSize> footer{};
            readExact(fd_,start+kFrameSize+bodyBytes,footer.data(),footer.size());
            if(get32(footer.data())!=kCommit || get32(footer.data()+4)!=2u ||
               get64(footer.data()+8)!=seq || get32(footer.data()+16)!=n ||
               get32(footer.data()+20)!=crc ||
               crc32(body.data(),body.size())!=crc)
                throw std::runtime_error("corrupt complete committed batch");
            std::vector<Command> decoded;
            decoded.reserve(n);
            for(uint32_t i=0;i<n;++i) decoded.push_back(decode(body.data()+i*kRecordSize));
            commands_.insert(commands_.end(),decoded.begin(),decoded.end());
            batches_.push_back(std::move(decoded));
            sequence_=seq;
            offset=start+total;
        }
        if(offset<size) {
            // Repair only an INCOMPLETE suffix. A fully sized but corrupted
            // batch above is an error and is never silently discarded.
            if(::ftruncate(fd_,offset)<0) throwErrno("truncate uncommitted tail");
            if(::fsync(fd_)<0) throwErrno("sync repaired batch tail");
        }
    }
    int fd_=-1;
    bool poisoned_=false;
    uint64_t sequence_=0;
    std::vector<Command> commands_;
    std::vector<std::vector<Command>> batches_;
};
} // namespace framed
} // namespace loblog
