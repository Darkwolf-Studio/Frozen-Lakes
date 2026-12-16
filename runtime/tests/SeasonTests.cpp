#include "LakeSeason.h"
#include "LakeClimateInput.h"
#include <cstdio>
using namespace lake_season;
#define CHECK(expr) do { if(!(expr)) { std::fprintf(stderr,"season check failed on line %d\n",__LINE__); return 1; } } while(false)
int main() {
    {
        // Original cut at the dock north of Ilinalta. West + north freeze
        // together but the southeast corner has no support.
        const Lake::Tile notch{-58,-174};
        std::vector<Cell> bank{{{-59,-174},4},{{-58,-173},9}};
        buildCornerRanks(bank,[](auto){return false;});
        auto corners=bankCorners(bank,[&](auto t){return t!=notch;});
        CHECK(corners.size()==1 && corners.at(notch).footprint({0,41})==13);
        CHECK(corners.at(notch).footprint({0,5})==1);
        CHECK(corners.at(notch).footprint({41,256})==0);
        CHECK(bankCorners(bank,[](auto){return true;}).empty());
        // No growth along a straight bank or between opposite sides of a channel.
        bank={{{-59,-174},4},{{-57,-174},4}};
        CHECK(bankCorners(bank,[](auto){return false;}).empty());
        bank={{{-39,-178},14},{{-38,-179},18},{{-37,-178},20},{{-38,-177},17}};
        buildCornerRanks(bank,[](auto){return false;});
        CHECK(bankCorners(bank,[](auto){return false;}).at({-38,-178}).footprint({0,41})==15);
    }
    namespace readings=lake_providers::climate;
    constexpr int calendar[]{4,4,1,1,1,2,2,2,3,3,3,4};
    constexpr int external[]{0,4,1,2,3,0};
    for(int i=0;i<12;++i) CHECK(readings::calendarSeason(float(i))==calendar[i]);
    CHECK(readings::calendarSeason(10,10,3)==4 && readings::calendarSeason(2,10,3)==4);
    CHECK(readings::calendarSeason(3,10,3)==1 && readings::calendarSeason(11,0,1)==3);
    Thermal normal{{0,0.4},10},slow=normal;
    advance(normal,Climate::cold,128,4,16,0,1,1);
    advance(slow,Climate::cold,128,4,16,0,.5,1);
    CHECK(std::abs(normal.front.amount()-.4-2*(slow.front.amount()-.4))<1e-7);
    slow=normal;
    const double beforeThaw=slow.front.amount();
    advance(normal,Climate::cold,128,2,22,0,1,1);
    advance(slow,Climate::cold,128,2,22,0,1,.5);
    CHECK(std::abs(beforeThaw-normal.front.amount()-2*(beforeThaw-slow.front.amount()))<1e-7);
    for(unsigned i=0;i<6;++i) CHECK(readings::fromSeasonsAPI(i)==external[i]);
    CHECK(readings::frostfallBias(-25)==1 && readings::frostfallBias(20)==-1);
    CHECK(readings::frostfallBias(-1)==0 && readings::frostfallBias(0)==0 && readings::frostfallBias(1)==0);
    CHECK(readings::frostfallBias(5)<0 && readings::frostfallBias(-5)>0);
    // A cool day is neutral, while a freezing region or blizzard can advance winter ice.
    CHECK(readings::survivalBias(0,30,100,100)==-.5f);
    CHECK(readings::survivalBias(3,30,100,100)==0.0f);
    CHECK(readings::survivalBias(6,30,100,100.5)==.5f);
    CHECK(readings::survivalBias(20,30,100,101)==1.0f);
    CHECK(!readings::survivalBias(30,30,100,100));
    CHECK(!readings::survivalBias(12,12,100,100)); // A patched freezing-water override.
    CHECK(!readings::survivalBias(-1,30,100,100));
    CHECK(!readings::survivalBias(21,30,100,100));
    CHECK(!readings::survivalBias(6,30,99,101)); // A stale quest after travel or suspension.
    CHECK(!readings::survivalBias(6,30,101,100)); // A save loaded at an earlier hour.
    Thermal pond,lake,north;
    for(auto* t:{&pond,&lake,&north}) advance(*t,Climate::mild,8,2,0,0);
    for(int h=1;h<=24;++h) {
        advance(pond,Climate::mild,8,4,h,0);
        advance(lake,Climate::mild,3200,4,h,0);
        advance(north,Climate::arctic,8,4,h,0);
    }
    CHECK(pond.front.amount()>lake.front.amount() && north.front.amount()>pond.front.amount());
    CHECK(mask(pond.front).contains(0) && !mask(pond.front).contains(255));
    advance(lake,Climate::mild,3200,4,500,0);
    CHECK(mask(lake.front).contains(255));
    advance(lake,Climate::mild,3200,1,524,0);
    CHECK(!mask(lake.front).contains(0) && mask(lake.front).contains(255));
    const auto outer=lake.front.shore;
    advance(lake,Climate::mild,3200,4,529,0);
    CHECK(lake.front.shore<outer && lake.front.center==1);
    advance(lake,Climate::mild,3200,2,1100,0);
    CHECK(lake.front.amount()==0 && !mask(lake.front).contains(0));

    Thermal local,remote;
    advance(local,Climate::cold,256,2,0,0);
    remote=local;
    for(int h=1;h<=240;++h) advance(local,Climate::cold,256,2,h,1);
    advance(remote,Climate::cold,256,2,240,1);
    CHECK(local.front.amount()==1 && remote.front.amount()==0);
    for(int h=241;h<=480;++h) advance(local,Climate::cold,256,4,h,-1);
    CHECK(local.front.amount()==0);
    CHECK(equilibrium(Climate::cold,1,.1)-equilibrium(Climate::cold,1,0)<.02);
    // A save may load at an earlier game clock. No negative/catch-up integration.
    advance(local,Climate::cold,256,4,240,1);
    CHECK(local.front.amount()==0 && local.lastHour==240);

    constexpr Mask full{0,256},open{0,0},some{24,120};
    // The old whole-cell rank switch produced a straight vertical step. A
    // four-cell ramp must share identical corner decisions on both sides.
    std::vector<Cell> cells{{{-2,-1},0},{{-1,-1},96},{{-2,0},96},{{-1,0},192}};
    buildCornerRanks(cells,[](Lake::Tile){return false;});
    CHECK(cells[0].cornerRanks[2]==96);
    CHECK(cells[0].cornerRanks[2]==cells[1].cornerRanks[3]);
    CHECK(cells[0].cornerRanks[2]==cells[2].cornerRanks[1]);
    CHECK(cells[0].cornerRanks[2]==cells[3].cornerRanks[0]);
    const Mask early{0,64},retreating{64,256};
    CHECK(cells[0].footprint(early)==11 && cells[3].footprint(early)==0);
    for(const auto& c:cells) {
        CHECK(c.footprint(full)==15 && c.footprint(open)==0);
        CHECK((c.footprint(early)^c.footprint(retreating))==15);
        CHECK((frontKey(c.tile,c.footprint(early))&15)==c.footprint(early));
    }
    buildCornerRanks(cells,[](Lake::Tile t){return t==Lake::Tile{-1,0};});
    CHECK(cells[3].footprint(early)==15 && cells[3].footprint(retreating)==0);
    CHECK(cells[0].cornerRanks[2]==0 && cells[1].cornerRanks[3]==0 && cells[2].cornerRanks[1]==0);
    auto hidden=[] { return true; };
    CHECK(visitMask({},open,false,0,hidden)==open);
    CHECK(visitMask({},open,true,0,hidden)==full); // Legacy save with no basin records.
    CHECK(visitMask(some,full,false,0,hidden)==some); // Restored exterior save.
    for(int distance:{0,10,29,299,301,315,340,360}) {
        CHECK(visitMask(full,open,false,distance,hidden)==full);
    }
    CHECK(visitMask(full,open,false,400,[]{return false;})==full); // Prior geometry still draining.
    CHECK(visitMask(full,open,false,361,hidden)==open);
    CHECK(visitMask({},some,false,0,hidden)==some); // Return from interior.
    Bounds footprint;
    footprint.include({-12,-50}); footprint.include({13,6});
    CHECK(footprint.distance({-15,-54})==4 && footprint.distance({13,6})==0);
    CHECK(footprint.overlaps({{-16,-64},16}) && !footprint.overlaps({{-32,-64},16}));
    CHECK(!Front(-.1,.2).valid() && !Front(.2,1.1).valid() && !Mask(257,257).valid());
    return 0;
}
