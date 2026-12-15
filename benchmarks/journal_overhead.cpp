// Reproducible synthetic in-memory vs fsync-on-every-command benchmark.
// This measures caller-side command time, not network or production latency.
#include "journaled_order_book.h"
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>
#include <unistd.h>
#include <vector>

using Clock=std::chrono::steady_clock;
struct Sample {
    std::vector<int64_t> ns;
    double elapsed=0.0;
    void print(const std::string& name) {
        std::sort(ns.begin(),ns.end());
        auto percentile=[this](std::size_t n,std::size_t d){
            return ns[(ns.size()-1)*n/d];
        };
        std::cout<<name<<" commands="<<ns.size()
                 <<" wall_ops_per_sec="<<(ns.size()/elapsed)
                 <<" p50_ns="<<percentile(50,100)
                 <<" p99_ns="<<percentile(99,100)
                 <<" p999_ns="<<percentile(999,1000)
                 <<" max_ns="<<ns.back()<<"\n";
    }
};
std::vector<loblog::Command> makeCommands(){
    std::vector<loblog::Command> cmds;
    cmds.reserve(1200);
    for(uint64_t i=0;i<400;++i){
        const uint64_t buyId=2*i+1,sellId=2*i+2;
        cmds.push_back({loblog::Kind::Submit,buyId,0,9900,10});
        cmds.push_back({loblog::Kind::Submit,sellId,1,10100,12});
        cmds.push_back({loblog::Kind::Cancel,buyId,0,0,0});
    }
    return cmds;
}
Sample benchmarkMemory(const std::vector<loblog::Command>& cmds){
    OrderBook book;
    Sample out;
    out.ns.reserve(cmds.size());
    const auto wall=Clock::now();
    for(const auto& cmd:cmds) {
        auto before=Clock::now();
        if(cmd.kind==loblog::Kind::Submit)
            book.addOrder({cmd.id,cmd.side==0?Side::BUY:Side::SELL,
                           cmd.price_ticks/100.0,cmd.quantity,cmd.id});
        else if(cmd.kind==loblog::Kind::Cancel) {
            if(!book.cancelOrder(cmd.id)) throw std::runtime_error("memory cancel failed");
        }
        auto after=Clock::now();
        out.ns.push_back(std::chrono::duration_cast<std::chrono::nanoseconds>(after-before).count());
    }
    out.elapsed=std::chrono::duration<double>(Clock::now()-wall).count();
    if(book.restingOrderCount()!=400) throw std::runtime_error("wrong memory final state");
    return out;
}
Sample benchmarkDurable(const std::vector<loblog::Command>& cmds){
    char path[]="/tmp/lob-bench-XXXXXX";
    const int fd=::mkstemp(path);
    if(fd<0) throw std::runtime_error("could not create temp benchmark journal");
    ::close(fd);
    try {
        loblog::JournaledOrderBook book(path);
        Sample out;
        out.ns.reserve(cmds.size());
        const auto wall=Clock::now();
        for(const auto& cmd:cmds) {
            auto before=Clock::now();
            book.execute(cmd);
            auto after=Clock::now();
            out.ns.push_back(std::chrono::duration_cast<std::chrono::nanoseconds>(after-before).count());
        }
        out.elapsed=std::chrono::duration<double>(Clock::now()-wall).count();
        if(book.book().restingOrderCount()!=400 || book.loggedCommands()!=cmds.size())
            throw std::runtime_error("wrong journaled final state");
        ::unlink(path);
        return out;
    } catch(...) {
        ::unlink(path);
        throw;
    }
}
int main() {
    const auto commands=makeCommands();
    std::cout<<"Synthetic single-thread workload: 1200 commands/run (800 submit, 400 cancel).\n"
             <<"All submissions non-crossing: prices are 99.00 bid / 101.00 ask.\n"
             <<"Journaled mode includes command validation, 32-byte append, fsync, in-memory apply.\n"
             <<"In-memory mode excludes journal append/fsync and executor validation.\n"
             <<"Numbers include per-command steady_clock sampling overhead, exclude setup and journal reopen.\n";
    for(int trial=1;trial<=3;++trial){
        auto memory=benchmarkMemory(commands);
        auto durable=benchmarkDurable(commands);
        std::cout<<"trial="<<trial<<"\n";
        memory.print("memory");
        durable.print("journaled");
    }
    return 0;
}
