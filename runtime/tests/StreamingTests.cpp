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
    check(pending(true,true,true,true,false,true)==Load::promote,"installed with collision");
    check(pending(false,true,true,true,true,false)==Load::discard,"moved away");
    check(pending(true,false,true,true,true,false)==Load::discard,"old owner");
    for(auto phase : {Phase::cancel, Phase::disabling, Phase::deleted}) {
        check(next(phase,false,false,true,true,true)==Cleanup::release,"stale or detached cell");
    }
    check(next(Phase::cancel,true,false,false,false,false)==Cleanup::wait,"loading at cancellation");
    check(next(Phase::cancel,true,false,true,false,false)==Cleanup::wait,"not yet mounted");
    check(next(Phase::cancel,true,false,true,true,false)==Cleanup::disable,"remove solid support");
    check(next(Phase::disabling,true,false,true,true,true)==Cleanup::wait,"no repeated disable");
    check(next(Phase::disabling,true,true,true,false,true)==Cleanup::wait,"root still owned");
    check(next(Phase::disabling,true,true,false,false,false)==Cleanup::wait,"detach work remains");
    check(next(Phase::disabling,true,true,false,false,true)==Cleanup::erase,"confirmed detach");
    check(next(Phase::deleted,true,true,false,false,true)==Cleanup::release,"release after delete");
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
    // Simulate cancellations interleaved with the loader for many tiles.
    for(int delay=0;delay<128;++delay) {
        auto phase=Phase::cancel;
        int disabled=0, deleted=0, released=0;
        for(int tick=0;tick<delay+9;++tick) {
            const bool model=tick>=delay && tick<delay+3;
            const bool mounted=model && tick>delay;
            auto op=next(phase,true,tick>=delay+2,model,mounted,tick>=delay+5);
            if(op==Cleanup::disable) {
                check(tick==delay+1,"premature disable");
                ++disabled;
                phase=Phase::disabling;
            } else if(op==Cleanup::erase) {
                check(tick==delay+5 && disabled==1,"deleted during detach");
                ++deleted;
                phase=Phase::deleted;
            } else if(op==Cleanup::release) {
                check(deleted==1,"lost owner during queued work");
                ++released;
                break;
            }
        }
        check(disabled==1 && deleted==1 && released==1,"exactly one teardown");
    }
}

