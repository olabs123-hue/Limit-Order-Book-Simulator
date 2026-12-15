// Synthetic preflight construction benchmark: old full-history replay vs
// new iterator-safe state cloning. NO fsync, network or batch acknowledgement.
#include "order_book.h"
#include <chrono>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <vector>

using Clock=std::chrono::steady_clock;
struct Command {
    bool cancel;
    Order order;
    uint64_t id;
};
void apply(OrderBook& book,const Command& c){
    if(c.cancel) {
        if(!book.cancelOrder(c.id)) throw std::runtime_error("replay cancel mismatch");
    } else book.addOrder(c.order);
}
int main(){
    constexpr int submissions=2500;
    constexpr int attempts=80;
    std::vector<Command> history;
    history.reserve(submissions*2);
    OrderBook live;
    for(int i=1;i<=submissions;++i){
        Order o{static_cast<uint64_t>(i),Side::BUY,99.0,10,static_cast<uint64_t>(i)};
        Command add{false,o,0};
        history.push_back(add);
        apply(live,add);
        if(i%5!=0){
            Command cancel{true,{},static_cast<uint64_t>(i)};
            history.push_back(cancel);
            apply(live,cancel);
        }
    }
    if(live.restingOrderCount()!=static_cast<std::size_t>(submissions/5))
        throw std::runtime_error("unexpected original state");
    const Order candidate{900000u,Side::SELL,100.0,1,900000u};
    std::cout<<"history_commands="<<history.size()
             <<" resting_orders="<<live.restingOrderCount()
             <<" lifetime_ids="<<submissions
             <<" iterations="<<attempts<<"\n";
    for(int trial=1;trial<=3;++trial) {
        volatile std::size_t sink=0;
        const auto replayStart=Clock::now();
        for(int n=0;n<attempts;++n){
            OrderBook scratch;
            for(const auto& cmd:history) apply(scratch,cmd);
            scratch.addOrder(candidate);
            sink += scratch.restingOrderCount();
        }
        const auto replayStop=Clock::now();
        const auto copyStart=Clock::now();
        for(int n=0;n<attempts;++n){
            OrderBook scratch(live);
            scratch.addOrder(candidate);
            sink += scratch.restingOrderCount();
        }
        const auto copyStop=Clock::now();
        const double replayUs=std::chrono::duration<double,std::micro>(replayStop-replayStart).count()/attempts;
        const double copyUs=std::chrono::duration<double,std::micro>(copyStop-copyStart).count()/attempts;
        std::cout<<std::fixed<<std::setprecision(3)
                 <<"trial="<<trial<<" history_replay_us="<<replayUs
                 <<" state_clone_us="<<copyUs
                 <<" ratio="<<(replayUs/copyUs)
                 <<" sink="<<sink<<"\n";
    }
}
