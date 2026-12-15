#pragma once
// POSIX-only append-only command journal for an educational matching engine.
// Version 1: fixed 32-byte LE records, CRC32, fsync per append.
// This log is not atomically coupled to applying the in-memory command.
#include <array>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <stdexcept>
#include <string>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include <vector>

namespace loblog {
enum class Kind : uint8_t { Submit=1, Cancel=2, Reduce=3, Amend=4 };
struct Command {
    Kind kind;
    uint64_t id;
    uint8_t side;       // 0 = buy, 1 = sell; required only for Submit
    int64_t price_ticks;
    int32_t quantity;
};
constexpr std::size_t kRecordSize=32;
constexpr uint32_t kMagic=0x31424F4Cu; // "LOB1" in little-endian
inline void put32(uint8_t* p, uint32_t v) {
    for (int i=0;i<4;++i) p[i]=static_cast<uint8_t>(v>>(i*8));
}
inline void put64(uint8_t* p, uint64_t v) {
    for (int i=0;i<8;++i) p[i]=static_cast<uint8_t>(v>>(i*8));
}
inline uint32_t get32(const uint8_t* p) {
    uint32_t v=0;
    for (int i=0;i<4;++i) v|=uint32_t(p[i])<<(i*8);
    return v;
}
inline uint64_t get64(const uint8_t* p) {
    uint64_t v=0;
    for (int i=0;i<8;++i) v|=uint64_t(p[i])<<(i*8);
    return v;
}
inline uint32_t crc32(const uint8_t* data, std::size_t len) {
    uint32_t crc=0xFFFFFFFFu;
    for (std::size_t i=0;i<len;++i) {
        crc^=data[i];
        for(int bit=0;bit<8;++bit)
            crc=(crc>>1) ^ ((crc&1)?0xEDB88320u:0u);
    }
    return ~crc;
}
inline std::array<uint8_t,kRecordSize> encode(const Command& cmd) {
    if (static_cast<unsigned>(cmd.kind)<1 || static_cast<unsigned>(cmd.kind)>4 ||
        cmd.id==0 || (cmd.kind==Kind::Submit && (cmd.side>1 || cmd.quantity<=0 || cmd.price_ticks<=0)) ||
        (cmd.kind==Kind::Reduce && cmd.quantity<=0) ||
        (cmd.kind==Kind::Amend && (cmd.quantity<=0 || cmd.price_ticks<=0))) {
        throw std::invalid_argument("invalid log command");
    }
    std::array<uint8_t,kRecordSize> r{};
    put32(r.data(),kMagic); r[4]=1; r[5]=static_cast<uint8_t>(cmd.kind); r[6]=cmd.side;
    put64(r.data()+8,cmd.id);
    put64(r.data()+16,static_cast<uint64_t>(cmd.price_ticks));
    put32(r.data()+24,static_cast<uint32_t>(cmd.quantity));
    put32(r.data()+28,crc32(r.data(),28));
    return r;
}
inline Command decode(const uint8_t* r) {
    if(get32(r)!=kMagic || r[4]!=1 || r[7]!=0 ||
       get32(r+28)!=crc32(r,28)) throw std::runtime_error("invalid journal record/CRC");
    Command cmd{static_cast<Kind>(r[5]),get64(r+8),r[6],
        static_cast<int64_t>(get64(r+16)),static_cast<int32_t>(get32(r+24))};
    // Validate command semantics as well as checksum. Re-encoding ensures
    // corrupted/unknown kinds and invalid quantities cannot be replayed.
    const auto checked=encode(cmd);
    if(std::memcmp(checked.data(),r,kRecordSize)!=0)
        throw std::runtime_error("invalid journal command encoding");
    return cmd;
}
inline void throwErrno(const char* action) {
    throw std::runtime_error(std::string(action)+": "+std::strerror(errno));
}
class Journal {
public:
    explicit Journal(const std::string& path) {
        fd_=::open(path.c_str(),O_RDWR|O_CREAT|O_CLOEXEC,0600);
        if(fd_<0) throwErrno("open journal");
        try { records_=readAndRepair(); }
        catch(...) { ::close(fd_); fd_=-1; throw; }
    }
    ~Journal() { if(fd_>=0) ::close(fd_); }
    Journal(const Journal&)=delete; Journal& operator=(const Journal&)=delete;
    const std::vector<Command>& records() const { return records_; }
    void append(const Command& command) {
        if (poisoned_) throw std::runtime_error("journal requires reopening after write failure");
        const auto data=encode(command);
        if(::lseek(fd_,0,SEEK_END)<0) { poisoned_=true; throwErrno("seek append"); }
        std::size_t written=0;
        while(written<data.size()) {
            const ssize_t n=::write(fd_,data.data()+written,data.size()-written);
            if(n<0 && errno==EINTR) continue;
            if(n<=0) { poisoned_=true; throwErrno("write journal"); }
            written+=static_cast<std::size_t>(n);
        }
        if(::fsync(fd_)<0) { poisoned_=true; throwErrno("fsync journal"); }
        records_.push_back(command);
    }
    // Experimental synchronous group append. Commands must be prevalidated by
    // the caller: this is a disk-log primitive, NOT a transactional matcher API.
    // All bytes are written before ONE fsync. No command should be acknowledged
    // or applied until this function returns successfully.
    void appendBatch(const std::vector<Command>& commands) {
        if (poisoned_) throw std::runtime_error("journal requires reopening after write failure");
        if (commands.empty()) return;
        if (commands.size() > 4096)
            throw std::invalid_argument("batch limited to 4096 commands");
        std::vector<uint8_t> bytes;
        bytes.reserve(commands.size()*kRecordSize);
        for (const auto& cmd : commands) {
            const auto record=encode(cmd); // validate entire batch before I/O
            bytes.insert(bytes.end(),record.begin(),record.end());
        }
        records_.reserve(records_.size()+commands.size()); // allocate before I/O
        if (::lseek(fd_,0,SEEK_END)<0) { poisoned_=true; throwErrno("seek batch"); }
        std::size_t written=0;
        while(written<bytes.size()) {
            const ssize_t n=::write(fd_,bytes.data()+written,bytes.size()-written);
            if(n<0 && errno==EINTR) continue;
            if(n<=0) { poisoned_=true; throwErrno("write batch"); }
            written+=static_cast<std::size_t>(n);
        }
        if(::fsync(fd_)<0) { poisoned_=true; throwErrno("fsync batch"); }
        records_.insert(records_.end(),commands.begin(),commands.end());
    }

private:
    std::vector<Command> readAndRepair() {
        const off_t size=::lseek(fd_,0,SEEK_END);
        if(size<0) throwErrno("size journal");
        const off_t complete=(size/static_cast<off_t>(kRecordSize))*kRecordSize;
        std::vector<Command> out;
        std::array<uint8_t,kRecordSize> r{};
        for(off_t off=0;off<complete;off+=static_cast<off_t>(kRecordSize)) {
            std::size_t readCount=0;
            while(readCount<r.size()) {
                const ssize_t n=::pread(fd_,r.data()+readCount,r.size()-readCount,off+readCount);
                if(n<0 && errno==EINTR) continue;
                if(n<=0) throwErrno("read journal");
                readCount+=static_cast<std::size_t>(n);
            }
            out.push_back(decode(r.data())); // reject corrupt full records
        }
        if(complete!=size) {
            if(::ftruncate(fd_,complete)<0) throwErrno("truncate torn tail");
            if(::fsync(fd_)<0) throwErrno("fsync repaired journal");
        }
        return out;
    }
    int fd_=-1;
    bool poisoned_=false;
    std::vector<Command> records_;
};
} // namespace loblog
