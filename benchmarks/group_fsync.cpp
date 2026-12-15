// Synthetic disk-journal microbenchmark: one fsync per N records.
// No matching-engine processing or client acknowledgement.
#include "durable_command_log.h"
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
struct TempPath {
    std::string path;
    TempPath() {
        char p[]="/tmp/lob-group-fsync-XXXXXX";
        const int fd=::mkstemp(p);
        if(fd<0) throw std::runtime_error("mkstemp failed");
        ::close(fd);
        path=p;
    }
    ~TempPath(){ ::unlink(path.c_str()); }
};
double run(int groupSize,const std::vector<loblog::Command>& commands) {
    TempPath temp;
    const auto start=Clock::now();
    {
        loblog::Journal journal(temp.path);
        for(std::size_t i=0;i<commands.size();) {
            const auto count=std::min<std::size_t>(groupSize,commands.size()-i);
            if(count==1) journal.append(commands[i]);
            else {
                const std::vector<loblog::Command> batch(commands.begin()+i,commands.begin()+i+count);
                journal.appendBatch(batch);
            }
            i+=count;
        }
        if(journal.records().size()!=commands.size()) throw std::runtime_error("wrong appended count");
    }
    const auto elapsed=std::chrono::duration<double>(Clock::now()-start).count();
    // Verify every acknowledged command can be decoded by a new journal instance.
    loblog::Journal recovered(temp.path);
    if(recovered.records().size()!=commands.size())
        throw std::runtime_error("recovery count mismatch");
    for(std::size_t i=0;i<commands.size();++i) {
        if(recovered.records()[i].id!=commands[i].id)
            throw std::runtime_error("recovery order mismatch");
    }
    return elapsed;
}
int main(){
    constexpr int total=1200;
    std::vector<loblog::Command> commands;
    commands.reserve(total);
    for(uint64_t i=1;i<=total;++i)
        commands.push_back({loblog::Kind::Submit,i,uint8_t(i%2),
            (i%2)?9900:10100,10});
    std::cout<<std::fixed<<std::setprecision(3);
    std::cout<<"synthetic journal-only, single-process, "<<total<<" records, 32 bytes each\n";
    std::cout<<"durable boundary: fsync after each full group; no matcher or client ack\n";
    std::cout<<"group_size,trial,elapsed_ms,records_per_second,fsync_calls\n";
    for(int trial=1;trial<=3;++trial) {
        for(const int group : {1,8,32,128}) {
            const double seconds=run(group,commands);
            std::cout<<group<<","<<trial<<","<<(seconds*1000.0)
                <<","<<(total/seconds)<<","<<((total+group-1)/group)<<"\n";
        }
    }
}
