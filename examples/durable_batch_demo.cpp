// Small standalone demo of the version-2 durable batch retry contract.
// POSIX-only: uses a fresh temporary file and cleans it up on normal exit.
// A clean restart is used to demonstrate replay; not a power-loss test.
#include "journaled_batch_order_book.h"
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>
#include <unistd.h>
#include <vector>

int main() {
    char path[]="/tmp/lob-portfolio-demo-XXXXXX";
    int fd=::mkstemp(path);
    if(fd<0) { std::cerr<<"mkstemp failed\n";return 1; }
    ::close(fd);
    const std::string journalPath=path;
    try {
        const std::vector<loblog::Command> sell{
            {loblog::Kind::Submit,101,1,10000,10}};
        const std::vector<loblog::Command> buy{
            {loblog::Kind::Submit,102,0,10000,6}};
        {
            loblog::framed::JournaledBatchOrderBook engine(journalPath);
            const auto a=engine.executeBatchWithSequence(1,sell);
            const auto b=engine.executeBatchWithSequence(2,buy);
            std::cout<<"Committed batches: "<<engine.committedBatches()
                     <<", resulting trades: "<<b.trades.size()<<"\n";
            if(a.duplicate || b.duplicate || b.trades.size()!=1 ||
               b.trades[0].quantity!=6)
                throw std::runtime_error("unexpected initial matching result");
            const auto resting=engine.book().restingQuantity(101);
            if(!resting || *resting!=4)
                throw std::runtime_error("unexpected remaining sell quantity");
        }
        // The journaled matching engine reconstructs both state and receipts.
        loblog::framed::JournaledBatchOrderBook recovered(journalPath);
        const auto duplicate=recovered.executeBatchWithSequence(2,buy);
        if(!duplicate.duplicate || duplicate.trades.size()!=1 ||
           duplicate.trades[0].buy_order_id!=102 ||
           duplicate.trades[0].sell_order_id!=101 ||
           duplicate.trades[0].quantity!=6 ||
           recovered.committedBatches()!=2)
            throw std::runtime_error("retry recovery mismatch");
        std::cout<<"Restarted journal: "<<recovered.committedBatches()
                 <<" committed batches; duplicate retry: "
                 <<std::boolalpha<<duplicate.duplicate<<"\n";
        std::cout<<"Recovered trade: buyer="<<duplicate.trades[0].buy_order_id
                 <<" seller="<<duplicate.trades[0].sell_order_id
                 <<" price="<<duplicate.trades[0].price
                 <<" qty="<<duplicate.trades[0].quantity<<"\n";
        std::cout<<"Resting sell qty: "
                 <<recovered.book().restingQuantity(101).value()<<"\n";
    } catch(const std::exception& e) {
        ::unlink(journalPath.c_str());
        std::cerr<<"demo failed: "<<e.what()<<"\n";
        return 1;
    }
    ::unlink(journalPath.c_str());
    return 0;
}
