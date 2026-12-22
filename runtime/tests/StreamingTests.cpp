#include "LakeStreaming.h"
#include "LakeModel.h"
#include <cstdlib>
#include <iostream>
#include <memory>

using namespace lake_streaming;

static void check(bool result, const char* name) {
    if(!result) {
        std::cerr << name << '\n';
        std::exit(1);
    }
}

int main() {
    {
        StartupBudget budget;
        check(StartupBudget::reserve(true,7,20) && StartupBudget::reserve(true,2,57),"leave room for bank placements");
        check(!StartupBudget::reserve(false,7,57) && !StartupBudget::reserve(true,6,56),"regular stream keeps its slots");
        check(!budget.available(10,52) && !budget.available(8,60),"crowd replacements still count");
        for(unsigned i=0;i<3;++i) {
            check(budget.available(7+i,57+i),"one slot per bank retry");
            ++budget.used;
        }
        check(!budget.available(0,0),"no burst after a missed tick");
    }
    {
        using Shape = std::shared_ptr<int>;
        DrawRetention<Shape> retired;
        auto leaf=std::make_shared<int>(17);
        const std::weak_ptr<int> queuedPass=leaf;
        retired.hold(leaf,UINT32_MAX-1);
        leaf.reset();
        for(unsigned step=0;step<8;++step) retired.drain(UINT32_MAX-1);
        check(!queuedPass.expired(),"same-frame ticks released a queued draw");
        retired.drain(0);
        check(!queuedPass.expired(),"draw freed before grace period wrapped");
        auto next=std::make_shared<int>(21);
        retired.hold(next,0);
        retired.drain(1);
        check(queuedPass.expired() && next.use_count()==2,"independent frame batches");
        retired.clear();
        check(next.use_count()==1,"preload must drop render pins");
    }
    check(!fits(1,1.f),"full-size root for a half-size ice tile");
    check(!fits(4,1.f),"undersized coarse ice");
    for(int span : {1,2,4,8}) check(fits(span,.5f*span),"normal ice scale");
    check(pending(true,true,false,true,false,false)==Load::wait,"uninstalled replacement");
    check(pending(true,true,true,false,false,false)==Load::wait,"model without collision");
    check(pending(true,true,false,false,false,true)==Load::wait,"slow loader owns request");
    check(pending(true,true,false,false,true,true)==Load::discard,"failed load");
    check(pending(true,true,true,true,false,false)==Load::wait,"promoted while cell was attaching");
    check(pending(true,true,true,true,false,true)==Load::wait,"timeout bypassed queued attachments");
    check(pending(true,true,true,true,true,false)==Load::promote,"installed with collision");
    check(pending(false,true,true,true,true,false)==Load::discard,"moved away");
    check(pending(true,false,true,true,true,false)==Load::discard,"old owner");
    check(quietCell(true,0,0,0),"empty cell queue");
    check(!quietCell(false,0,0,0) && !quietCell(true,1,0,0) &&
          !quietCell(true,0,1,0) && !quietCell(true,0,0,1),"ignored queued work");
    QuietPeriod missing;
    check(!missing.reached(true,15) && !missing.reached(true,15) &&
          !missing.reached(false,17) && !missing.reached(true,19) &&
          !missing.reached(true,21) && missing.reached(true,22),"temporary collision loss");
    // A previously ready neighbor can disappear during a multi-frame
    // handoff. Keep the old support if the new collision no longer fits.
    const Lake::Patch old{{0,0},2};
    const std::vector<Lake::Patch> fine{{{0,0},1},{{1,0},1},{{0,1},1},{{1,1},1}};
    float corner=.5f;
    auto ready=[&](Lake::Patch p) {
        return fits(p.size,p.first==Lake::Tile{1,1} ? corner : .5f);
    };
    auto canOpen=[&] {
        return Lake::pressureHandoffReady({0,0},[&](Lake::Patch p){return p==old;},
            [](Lake::Patch){return false;},[&](Lake::Tile t){return ready({t,1});});
    };
    check(canOpen() && Lake::mayRetire(old,fine,{},0,ready),"ready before handoff");
    corner=1.f;
    check(!canOpen() && !Lake::mayRetire(old,fine,{},0,ready),"neighbor changed during handoff");
    corner=.5f;
    check(canOpen() && Lake::mayRetire(old,fine,{},0,ready),"replacement restored");
    {
        Budget budget;
        Retirement created{UINT32_MAX};
        check(created.advance(false,true,true,UINT32_MAX,budget)==Cleanup::wait,"cancelled in placement frame");
        check(created.advance(false,true,true,0,budget)==Cleanup::disable,"cancellation lost across wrap");
    }
    // Queue cancellations at different offsets, including frame counter wrap.
    for(unsigned delay=0;delay<128;++delay) {
        Retirement state;
        Budget budget;
        unsigned disabled=0,deleted=0,released=0;
        for(unsigned tick=0;tick<=delay+15;++tick) {
            const auto frame=UINT32_MAX-12+tick;
            const bool resident=(tick>=delay && tick<delay+4) || tick==delay+7;
            const bool idle=tick>=delay+2 && tick!=delay+5;
            const auto op=state.advance(tick>=delay+3,resident,idle,frame,budget);
            if(op==Cleanup::disable) {
                check(tick==delay+2,"premature disable");
                ++disabled;
            } else if(op==Cleanup::erase) {
                check(tick==delay+11 && disabled==1,"deleted during detach or reattachment");
                ++deleted;
            } else if(op==Cleanup::release) {
                check(tick==delay+14 && deleted==1,"lost owner during queued work");
                ++released;
                break;
            }
            check(state.advance(tick>=delay+3,resident,idle,frame,budget)==Cleanup::wait,
                  "repeated teardown on a single frame");
        }
        check(disabled==1 && deleted==1 && released==1,"exactly one teardown");
    }
    // Retire a whole travel band while a newly broken hole needs to open.
    std::vector<Retirement> band(753);
    Budget budget;
    unsigned releases=0;
    for(unsigned frame=0;frame<100;++frame) {
        unsigned disables=0,erases=0;
        for(auto& state:band) {
            const bool mounted=state.phase==Phase::cancel;
            auto op=state.advance(!mounted,mounted,true,frame,budget);
            disables+=op==Cleanup::disable;
            erases+=op==Cleanup::erase;
            if(frame==99) releases+=op==Cleanup::release;
        }
        check(disables<=Budget::limit && erases<=Budget::limit,"teardown burst");
        if(frame==0) {
            Retirement rim;
            check(!budget.canDisable(frame),"ordinary cleanup budget not enforced");
            check(rim.advance(false,true,false,frame,budget,true)==Cleanup::wait,"urgent removal during attach");
            check(rim.advance(false,true,true,frame,budget,true)==Cleanup::disable,"rim queued behind travel");
        }
    }
    check(releases==band.size(),"teardown starvation");
}
