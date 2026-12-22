#include "LakePathsModel.h"
#include <cstdlib>
#include <iostream>

using namespace lake_paths;

static void check(bool result, const char* name) {
    if(!result) {
        std::cerr << name << '\n';
        std::exit(1);
    }
}

int main() {
    {
        BorderBounds b;
        check(!b.nearEdge(0,0,10,10),"empty border groups have no neighbours");
        b.add({Corner{-23360,-49570,612},Corner{-23350,-49520,300}});
        check(b.nearEdge(-23342,-49512,-23000,-49500),"include the full border tolerance on both axes");
        check(!b.nearEdge(-23341,-49512,-23000,-49500),"skip a distant border group");
        b.add({Corner{-23600,-49680,910},Corner{-23300,-49800,610}});
        check(b.nearEdge(-23800,-49808,-23608,-49808),"a second edge expands the bounds");
        check(!b.nearEdge(-23800,-49809,-23608,-49809),"do not widen the step tolerance");
    }
    check(!mayForgetIdentity(7) && !mayForgetIdentity(2),"keep the ID for every outstanding path search");
    check(mayForgetIdentity(1),"retire the old ID with the last private owner");
    check(deferFirstRaise(false,true,true,false),"do not replan every partial sheet while loading");
    check(!deferFirstRaise(true,true,true,false) && !deferFirstRaise(false,true,true,true),
          "holes and settled surfaces can update");

    const auto identity=[](auto f){return f;};
    const std::array<int,4> queued{0,1,6,7};
    check(!localIceReady(queued,identity,[](int d){return d!=1;}),"wait for missing local support");
    check(!localIceReady(queued,identity,[](int d){return d<6;}),"outer edge of a crossing still has to load");
    check(localIceReady(queued,identity,[](int d){return d<=6;}),"open local routes while distant sheets stream");
    check(!localIceReady(std::array{7,10},identity,[](int){return true;}),"no nearby ice is not a completed crossing");
    {
        const auto sheet=[](float,float){return std::optional{612.f};};
        const Corner ashore{0,0,630}, target{1600,0,612};
        check(pursuitSpan(ashore,target,1600,sheet),"supported approach");
        check(!pursuitSpan(ashore,target,1600,[](float x,float){return x<12 ? std::nullopt : std::optional{612.f};}),
            "do not change a move that starts on dry land");
        check(!pursuitSpan(ashore,target,1600,[](float x,float){return x==800 ? std::nullopt : std::optional{612.f};}),
            "missing support stops a pursuit retry");
        check(!pursuitSpan(ashore,{1600,0,500},1600,sheet) && !pursuitSpan(ashore,{150,0,612},150,sheet),
            "leave submerged and close targets alone");
        CircleProgress stalled, advancing;
        int retries=0;
        for(unsigned ms=100;ms<=3200;ms+=100) {
            retries+=stalled.reconsider(ms,1600,1);
            check(!advancing.reconsider(ms,1700.f-ms*.17f,1),"do not interrupt a closing attack");
        }
        check(retries==1,"one rethink during sustained sideways movement");
        check(!stalled.reconsider(8500,1600,1) && !stalled.reconsider(9900,1600,1),"a pause resets the clock");
        for(unsigned ms=10000;ms<=11800;ms+=100)
            check(!stalled.reconsider(ms,1600,ms<11000?1:2),"a new movement thread gets a fresh window");
        PursuitProgress blocked,closing,retreat,slow,strafing;
        unsigned failures=0,circles=0;
        for(unsigned ms=100;ms<=20000;ms+=100) {
            const float id=float(ms/1200);
            blocked.observe(ms,target,1600);
            closing.observe(ms,target,3200.f-ms*.12f);
            retreat.observe(ms,{float(ms)*.2f,0,612},1600);
            slow.observe(ms,target,1600);
            strafing.observe(ms,target,1600);
            if(blocked.waiting(ms,id)) {
                check(ms>=2500,"no early failure");
                ++failures;
            }
            check(!closing.waiting(ms,id) && !retreat.waiting(ms,id),"let real progress and moving targets continue");
            check(!slow.waiting(ms,10),"one long request is not multiple failures");
            if(strafing.reconsiderCircle(ms,1600,1)) ++circles;
        }
        check(failures==2 && circles==1,"limited retries without progress");
        check(!slow.waiting(22000,11),"stale sample");
        slow.observe(22000,target,1600);
        check(!slow.waiting(22000,12),"eligibility gap resets requests");
        PursuitProgress loop;
        unsigned retargets=0;
        for(unsigned ms=100;ms<=4600;ms+=100) {
            loop.observe(ms,target,1600);
            if(ms<850 || ms>=3000) retargets+=loop.waiting(ms,ms<850 ? 4 : 7);
            else loop.reconsiderCircle(ms,1600,42);
        }
        check(retargets==1,"a circle between failed searches cannot reset the approach");
        loop.observe(4700,target,1430);
        check(!loop.waiting(4700,8),"a closing approach starts a new window");
        PursuitProgress delayed;
        for(unsigned ms=100;ms<=6000;ms+=100) {
            delayed.observe(ms,target,1630);
            if(ms>=1200 && ms<=2000) check(!delayed.waiting(ms,85.454f),"allow a first wait");
            if(ms>=2600 && ms<=3000) check(!delayed.waiting(ms,86.860f),"let a fresh retry finish");
            if(ms==3100) delayed.moving();
            if(ms>=3400) check(!delayed.waiting(ms,87.2f),"movement clears old retry history");
        }
    }
    const std::vector<int> water{0,waterFlag|1}, dry{0,waterFlag|deletedFlag};
    check(arrivedOverIce(true,true,water,identity),"late, unlinked water after the first empty listing");
    check(!arrivedOverIce(true,true,dry,identity),"disabled water and dry terrain stay idle");
    check(!arrivedOverIce(true,false,water,identity) && !arrivedOverIce(false,true,water,identity),
          "unchanged or out-of-ring water does not schedule a round");
    // A strip of lake bed at z 400 between two banks at z 620. Corners 0-3
    // are the west bank, 4-7 the bed, 8-11 the east bank. The water is at 600
    // and the ice top at 612 over x in [0, 1000).
    const std::vector<Corner> corners{
        {-200,0,620},{-200,100,620},{0,0,598},{0,100,598},
        {300,0,400},{300,100,400},{700,0,400},{700,100,400},
        {1000,0,598},{1000,100,598},{1200,0,620},{1200,100,620}};
    const std::uint16_t W=waterFlag;
    const std::vector<Triangle> triangles{
        {{0,2,1},0},{{1,2,3},0},
        {{2,4,3},W},{{3,4,5},W},
        {{4,6,5},W},{{5,6,7},W},
        {{6,8,7},W},{{7,8,9},W},
        {{8,10,9},0},{{9,10,11},0}};
    const auto ice=[](float x,float) -> std::optional<float> {
        if(x>=0 && x<1000) return 612.f;
        return {};
    };
    auto p=plan(triangles,corners,ice);
    check(p.valid,"a plain lake bed plans");
    check(p.count==6,"every Water triangle under the ice is raised");
    for(int i:{0,1,8,9}) check(!p.lifted[i],"dry triangles stay");
    check(p.height[2]==598 && p.height[3]==598 && p.height[8]==598 && p.height[9]==598,
          "a corner the bank shares never moves: the sheet slopes up to it");
    for(int i:{4,5,6,7}) check(p.height[i]==612,"bed corners go to the ice top");
    for(int i:{0,1,10,11}) check(p.height[i]==corners[i].z,"bank corners stay");
    check(flagsFor(W|1,true,true)==1,"a raised triangle loses only the Water bit");
    check(flagsFor(1,true,false)==(W|1),"a put-back triangle gets the Water bit again, other bits kept");
    check(flagsFor(5,false,true)==5,"a dry triangle's bits are never touched");
    check(flagsFor(5,false,false,true)==(W|5),"a flooded dry triangle gets the Water bit, other bits kept");
    check(flagsFor(W|5,false,false,false)==5,"a dry triangle no longer flooded gets its own flags back");

    const auto holed=[](float x,float) -> std::optional<float> {
        if(x>=0 && x<1000 && !(x>=420 && x<580)) return 612.f;
        return {};
    };
    p=plan(triangles,corners,holed);
    check(p.valid && !p.lifted[4] && !p.lifted[5] && p.lifted[2] && p.lifted[6],"a hole stays open water");
    check(p.height[4]==612,"a corner a raised triangle uses goes up even beside a hole");
    check(std::ranges::none_of(p.flooded,[](auto f){ return f!=0; }),"nothing is flooded where no dry triangle moved");

    std::vector<Triangle> shelfInHole=triangles;
    shelfInHole[4].flags=0;
    p=plan(shelfInHole,corners,holed);
    check(p.valid && p.flooded[4] && !p.lifted[4],"a dry shelf in a hole whose corners rose is kept off the paths");
    check(!p.flooded[0] && !p.flooded[8],"the banks are never flooded");

    std::vector<Corner> steep=corners;
    std::vector<Triangle> steepBank=triangles;
    steep.push_back({40,50,400});
    steepBank.push_back({{0,1,12},0});
    steepBank.push_back({{2,12,4},W});
    p=plan(steepBank,steep,ice);
    check(p.valid && p.height[12]==612,"a bed corner of a steep bank rises with the sheet");
    check(!p.flooded[10],"a steep bank triangle reaching the shore is never flooded: the way onto the ice stays open");

    p=plan(triangles,corners,[](float,float){ return std::optional<float>{}; });
    check(p.valid && p.count==0,"no ice raises nothing");
    for(std::size_t i=0;i<corners.size();++i) check(p.height[i]==corners[i].z,"no ice moves no corner");

    const auto low=[](float x,float) -> std::optional<float> {
        if(x>=0 && x<1000) return 350.f;
        return {};
    };
    p=plan(triangles,corners,low);
    check(p.valid && p.count==0,"a Water triangle above the ice top is a different water and is not raised");

    std::vector<Corner> rock=corners;
    rock[5].z=640;
    p=plan(triangles,rock,ice);
    check(p.valid && p.height[5]==640,"a corner above the ice stays where it is");

    std::vector<Corner> shelf=corners;
    std::vector<Triangle> rocky=triangles;
    shelf[5].z=300;
    rocky.push_back({{4,5,6},0});
    p=plan(rocky,shelf,ice);
    check(p.valid && p.height[5]==612 && p.height[4]==612,"a dry rock deep on the bed does not hold its corners down");
    check(p.height[2]==598,"the shore corner still stays");
    check(!p.flooded[10],"a dry rock under unbroken ice stays walkable");

    const auto narrow=[](float x,float) -> std::optional<float> {
        if(x>=0 && x<1000 && !(x>=460 && x<560)) return 612.f;
        return {};
    };
    p=plan(triangles,corners,narrow);
    check(p.valid && !p.lifted[4] && !p.lifted[5],"a hole inside a triangle, missing its middle, still keeps it off the paths");
    check(p.lifted[2] && p.lifted[3] && p.lifted[6] && p.lifted[7],"the triangles beside a hole still rise");

    const auto seam=[](float x,float) -> std::optional<float> {
        if(x>=0 && x<500) return 612.f;
        if(x>=500 && x<=1000) return 700.f;
        return {};
    };
    p=plan(triangles,corners,seam);
    check(p.valid && !p.lifted[4] && !p.lifted[5],"a triangle over a seam between two sheets of different height is left as it is");
    check(p.lifted[2] && p.lifted[7],"the triangles wholly on one sheet still rise");
    std::vector<Corner> distant=corners;
    distant[6].x=2e12f;
    check(plan(triangles,distant,ice).valid,"a triangle of any size is judged with a bounded number of points");

    // An obstacle cut while raised: triangle 4 (lifted) is deleted and two
    // pieces of it are added after the old triangles, with a new corner 12 made
    // at the ice top, under a bridge at z 1000 cut at the very same place.
    const auto close=[](float a,float b){ return std::abs(a-b)<.01f; };
    std::vector<Corner> deckCorners=corners;
    std::vector<Triangle> deck=triangles;
    for(int i:{4,5,6}) deckCorners.push_back({corners[i].x,corners[i].y,1000});
    deck.push_back({{12,14,13},0});
    const Base base{deck,deckCorners};
    p=plan(deck,deckCorners,ice);
    check(p.valid && p.lifted[4] && !p.lifted[10] && p.height[12]==1000,"a bridge over the ice stays as it is");
    std::vector<Triangle> up=deck;
    std::vector<Corner> upCorners=deckCorners;
    const auto raise=[&](const Plan& how) {
        for(std::size_t i=0;i<up.size();++i) up[i].flags=flagsFor(up[i].flags,(base.triangles.size()>i ? base.triangles[i].flags : up[i].flags) & W,how.walks(i),how.flooded[i]!=0);
        for(std::size_t i=0;i<upCorners.size();++i) upCorners[i].z=how.height[i];
    };
    raise(p);
    const std::vector<Triangle> whole=up;
    const std::vector<Corner> wholeCorners=upCorners;
    up[4].flags|=deletedFlag;
    up[10].flags|=deletedFlag;
    upCorners.push_back({433,33,612});
    upCorners.push_back({433,33,1000});
    up.push_back({{4,6,15},0});
    up.push_back({{6,5,15},0});
    up.push_back({{12,14,16},0});
    up.push_back({{14,13,16},0});
    std::vector<Triangle> back=up;
    std::vector<Corner> backCorners=upCorners;
    check(!restore(back,backCorners,base),"a cut navmesh is not its base alone");
    check((back[11].flags & W) && (back[12].flags & W),"the pieces of a cut in the ice are Water again with their parent");
    check(close(backCorners[15].z,400),"a corner a cut added goes back to its parent's bed height");
    check(!(back[13].flags & W) && !(back[14].flags & W) && close(backCorners[16].z,1000),
          "the pieces of a cut in a bridge at the same place stay dry and up on the bridge");
    for(std::size_t i=0;i<deckCorners.size();++i) check(backCorners[i].z==deckCorners[i].z,"every corner of the base gets its own height back");
    p=plan(back,backCorners,ice);
    check(p.valid && p.lifted[11] && p.lifted[12] && p.height[15]==612 && p.height[16]==1000,"the pieces rise again with the sheet, the bridge does not");

    // The cut is undone: the lists are shorter than when the pieces were
    // raised, and the parent is live again.
    up=whole;
    upCorners=wholeCorners;
    check(restore(up,upCorners,base),"an undone cut leaves the base alone");
    for(std::size_t i=0;i<deck.size();++i) check(up[i].flags==deck[i].flags,"every triangle gets its own flags back after an undone cut");
    for(std::size_t i=0;i<deckCorners.size();++i) check(upCorners[i].z==deckCorners[i].z,"every corner is back on the bed after an undone cut");
    // Every Water triangle cut away for a moment: still known as raised.
    up=whole;
    upCorners=wholeCorners;
    for(std::size_t i=0;i<triangles.size();++i) if(triangles[i].flags & W) up[i].flags|=deletedFlag;
    restore(up,upCorners,base);
    check((up[4].flags & W) && upCorners[4].z==400,"a raise is taken back while its triangles are deleted too");
    // Another cut after the first takes the same numbers for other pieces.
    up=whole;
    upCorners=wholeCorners;
    up[5].flags|=deletedFlag;
    upCorners.push_back({566,66,612});
    up.push_back({{5,6,15},0});
    const Base cutWhenRaised{back,backCorners};
    check(!restore(up,upCorners,cutWhenRaised) && close(upCorners[15].z,400) && (up[11].flags & W),
          "a piece is known by where it lies, not by its number");
    // Both cuts undone, then the bridge alone cut again: its new corner takes
    // number 15 at the very place the ice cut's corner 15 had in that base.
    up=whole;
    upCorners=wholeCorners;
    up[10].flags|=deletedFlag;
    upCorners.push_back({433,33,1000});
    up.push_back({{12,14,15},0});
    up.push_back({{14,13,15},0});
    check(!restore(up,upCorners,cutWhenRaised) && close(upCorners[15].z,1000) && !(up[11].flags & W) && !(up[12].flags & W),
          "a bridge cut reusing an old cut's corner number and place keeps its height and stays dry");

    // A 100-unit edge wholly inside an opening, between two triangles whose
    // own points all bear.
    const std::vector<Corner> pair{{0,0,400},{0,100,400},{900,50,400},{-900,50,400}};
    const std::vector<Triangle> halves{{{0,2,1},W},{{0,1,3},W}};
    const auto everywhere=[](float,float){ return std::optional<float>{612.f}; };
    const auto slot=[](float x,float y){ return std::abs(x)<8 && y>-10 && y<110; };
    check(plan(halves,pair,everywhere).count==2,"two triangles under unbroken ice rise");
    check(plan(halves,pair,everywhere,slot).count==0,"an opening over the edge between them keeps both off the paths");
    const auto slotted=[&](float x,float y){ return slot(x,y) ? std::optional<float>{} : std::optional<float>{612.f}; };
    check(plan(halves,pair,slotted).count==0,"so does ice that does not bear along the edge");
    // At the shore an opening counts where missing ice does not.
    const auto shoreHole=[](float x,float y){ return x>5 && x<45 && y>-10 && y<110; };
    const auto late=[](float x,float){ return x>=45 && x<1000 ? std::optional<float>{612.f} : std::optional<float>{}; };
    p=plan(triangles,corners,late);
    check(p.lifted[2],"ice that starts a little off the bank still leads ashore");
    p=plan(triangles,corners,late,shoreHole);
    check(!p.lifted[2] && !p.lifted[3] && p.lifted[4],"a hole at the bank closes the way ashore there");
    // A hole inside a shore triangle that touches none of its edges.
    const auto innerHole=[](float x,float y){ return x>10 && x<95 && y>15 && y<55; };
    p=plan(triangles,corners,ice,innerHole);
    check(!p.lifted[2] && p.lifted[3] && p.lifted[4],"a hole inside a shore triangle off all its edges keeps it off the paths");
    // A hole of radius 8 inside a shore triangle, between the points asked:
    // its outline still keeps the triangle off the paths.
    std::vector<Corner> smallHole;
    for(int k=0;k<8;++k) smallHole.push_back({25.f+8.f*std::cos(k*.785398f),40.f+8.f*std::sin(k*.785398f),0.f});
    const auto smallAt=[&](float x,float y){ return std::hypot(x-25.f,y-40.f)<8.f; };
    const auto smallOutline=[&](float minX,float minY,float maxX,float maxY) {
        return maxX<17.f || minX>33.f || maxY<32.f || minY>48.f ? std::vector<std::vector<Corner>>{} : std::vector<std::vector<Corner>>{smallHole};
    };
    p=plan(triangles,corners,ice,smallAt);
    check(p.lifted[2],"the points asked of a shore triangle all miss a hole of radius 8 between them");
    p=plan(triangles,corners,ice,smallAt,smallOutline);
    check(!p.lifted[2] && p.lifted[4],"its outline keeps the triangle off the paths");
    check(overlaps({0,0,0},{100,0,0},{0,100,0},{{-10,-10,0},{200,-10,0},{200,200,0},{-10,200,0}}),"a triangle wholly inside an outline overlaps it");
    check(overlaps({0,0,0},{100,0,0},{0,100,0},{{-10,40,0},{200,40,0},{200,45,0},{-10,45,0}}),"an outline crossing a triangle overlaps it");
    check(!overlaps({0,0,0},{100,0,0},{0,100,0},{{60,60,0},{90,60,0},{90,90,0},{60,90,0}}),"an outline beside a triangle does not");
    // Open water along the shore wider than the gap the ice may leave there.
    const auto thaw=[](float x,float){ return x>=90 && x<1000 ? std::optional<float>{612.f} : std::optional<float>{}; };
    p=plan(triangles,corners,thaw);
    check(!p.lifted[2] && !p.lifted[3] && p.lifted[4],"a strip of open water along the shore keeps the shore triangles off the paths");
    // A dry rock on the bed with a hole inside it that touches none of its edges.
    std::vector<Triangle> holedRock=triangles;
    holedRock[4].flags=0;
    const auto rockHole=[](float x,float y){ return x>380 && x<470 && y>15 && y<45; };
    p=plan(holedRock,corners,ice,rockHole);
    check(p.flooded[4],"a dry rock with a hole inside it is kept off the paths");

    // Ilinalta, fully frozen: 000FE28A triangle 278 and 0010FC45 triangle 151
    // meet at y -53248 from x -41600 to -41014.5, the one raised to 612, the
    // other a dry shelf left at 360 to 389.3.
    const std::vector<Corner> north{{-41600,-53248,360},{-41014.5f,-53248,389.3f},{-41300,-52900,380}};
    const std::vector<Triangle> raisedSide{{{0,1,2},std::uint16_t(W|1)}};
    const std::array<Corner,2> shelfEdge{Corner{-41014.5f,-53248,389.3f},Corner{-41600,-53248,360}};
    p=plan(raisedSide,north,everywhere);
    check(p.lifted[0] && p.walks(0),"the lake side rises");
    Plan linked=p;
    closeLinks(raisedSide,north,linked,{{0,0,true,{shelfEdge}}});
    check(linked.lifted[0] && !linked.walks(0) && linked.height[0]==612,"a link whose far side lies 252 units lower is kept closed");
    const std::array<Corner,2> shelfRaised{Corner{-41014.5f,-53248,612},Corner{-41600,-53248,612}};
    linked=p;
    closeLinks(raisedSide,north,linked,{{0,0,true,{shelfRaised}}});
    check(linked.walks(0),"it opens once both sides end at one height");
    linked=p;
    closeLinks(raisedSide,north,linked,{{0,0,true,{}}});
    check(!linked.walks(0),"a link to a navmesh that is not loaded stays closed");
    // The player and ice stay put. Each listing is one watch tick. A change
    // of the far side alone must reopen or close the cached route.
    {
        constexpr std::uint32_t nearID=0xFE28A, farID=0x10FC45;
        std::unordered_map<std::uint32_t,int> prior, live{{nearID,1}};
        const auto changes=[&]{ return changedMeshes(prior,live,[](int version){ return version; }); };
        changes();
        LinkWatch watch;
        watch.track(true,farID,shelfRaised);
        check(!watch.meets(shelfEdge),"a portal ignores overlapping edges from unrelated meshes");
        check(changes().empty(),"a still absent neighbour does not force a retry");
        live.emplace(42,1);
        check(!watch.affected(changes()),"an unrelated arrival leaves the plan alone");
        live.emplace(farID,1);
        check(watch.affected(changes()),"a portal target loading late wakes the plan");
        linked=p;
        closeLinks(raisedSide,north,linked,{{0,0,true,{shelfRaised}}});
        check(linked.walks(0) && changes().empty(),"a late matching edge opens the route once");
        ++live[farID];
        check(watch.affected(changes()),"a replacement losing the matching edge wakes the old neighbour");
        linked=p;
        closeLinks(raisedSide,north,linked,{{0,0,true,{}}});
        check(!linked.walks(0),"losing the far edge closes the route");
        live.erase(farID);
        check(watch.affected(changes()) && changes().empty(),"a disappearing target is reported exactly once");
        live.emplace(farID,2);
        check(watch.affected(changes()),"the same object returning after a gap is an arrival");
        LinkWatch shore;
        shore.track(false,0,shelfRaised);
        check(shore.meets(shelfEdge) && !shore.meets({Corner{0,0,612},Corner{0,100,612}}),
              "only a new edge beside an unlinked border affects that border");
    }
    linked=p;
    closeLinks(raisedSide,north,linked,{{0,0,false,{}}});
    check(linked.walks(0),"a shore edge with nothing beside it is no link");
    // One edge beside two of the other navmesh, one raised and one left low:
    // closed, whichever of the two the game has recorded.
    const std::array<Corner,2> westHalf{Corner{-41600,-53248,612},Corner{-41300,-53248,612}}, eastHalf{Corner{-41300,-53248,375},Corner{-41014.5f,-53248,389.3f}};
    for(const auto& sides : {std::vector{westHalf,eastHalf},std::vector{eastHalf,westHalf}}) {
        linked=p;
        closeLinks(raisedSide,north,linked,{{0,0,true,sides}});
        check(!linked.walks(0),"an edge beside a raised and a low one stays closed, in either order");
    }
    check(!stepBetween({0,0,612},{600,0,612},{600,0,400},{900,0,400}),"edges that only touch at an end are not beside each other");
    check(!stepBetween({0,0,612},{600,0,612},{0,50,400},{600,50,400}),"nor are edges that run some way apart");
    const std::vector<Triangle> drySide{{{0,1,2},1}};
    p=plan(drySide,north,[](float,float){ return std::optional<float>{}; });
    closeLinks(drySide,north,p,{{0,0,true,{shelfRaised}}});
    check(!p.flooded[0],"the side that never moved is left alone: the raised side closes the link for both");
    check(close(*stepBetween({0,0,612},{600,0,612},{900,0,612},{300,0,400}),212),"edges that only partly lie beside each other are compared where they do");
    check(!stepBetween({0,0,612},{100,0,612},{200,0,612},{300,0,612}),"edges that do not lie beside each other have no step");

    // A rock of two dry triangles on the bed whose shared corner touches no
    // Water triangle: the raise is carried across it, so no pit is left.
    std::vector<Corner> pit=corners;
    std::vector<Triangle> twoRock=triangles;
    pit.push_back({500,50,300});
    const auto q=static_cast<std::uint16_t>(pit.size()-1);
    twoRock[4]={{4,6,q},0};
    twoRock[5]={{5,q,7},0};
    twoRock.push_back({{4,q,5},0});
    twoRock.push_back({{6,7,q},0});
    p=plan(twoRock,pit,ice);
    check(p.valid && p.height[q]==612,"a corner shared only by deep dry triangles rises with them");
    check(std::ranges::any_of(moved(pit,p),[&](const auto& m){ return m.first==q && m.second==612; }),
          "the copy is given every corner the plan moves, one no Water triangle touches included");
    check(std::ranges::none_of(moved(pit,p),[](const auto& m){ return m.first<4 || (m.first>7 && m.first<12); }),
          "the copy leaves every bank corner where it is");
    for(std::size_t i:{4u,5u,10u,11u}) check(!p.flooded[i],"a rock on the bed under unbroken ice stays walkable");
    p=plan(twoRock,pit,holed);
    check(p.valid && p.flooded[10],"a deep dry triangle over a hole is still kept off the paths");
    // A deep dry rock on the 612 sheet sharing a corner with a Water triangle
    // raised to the 700 sheet across a seam at x 500.
    const std::vector<Corner> across{{100,0,300},{100,100,300},{520,50,300},{900,0,400},{900,100,400}};
    const std::vector<Triangle> rockBySeam{{{0,1,2},0},{{2,3,4},W}};
    const auto twoSheets=[](float x,float) -> std::optional<float> {
        if(x>=0 && x<500) return 612.f;
        if(x>=500 && x<1000) return 700.f;
        return {};
    };
    p=plan(rockBySeam,across,twoSheets);
    check(p.valid && p.lifted[1] && p.height[2]==700,"the Water triangle on the higher sheet rises to it");
    check(p.height[0]==300 && p.height[1]==300,"a rock on the lower sheet does not carry the higher sheet's top on");
    check(p.flooded[0],"and is kept off the paths, as it would stand 88 units over its own ice");

    std::vector<Triangle> gone=triangles;
    gone[4].flags=W|deletedFlag;
    gone[0].flags=deletedFlag;
    p=plan(gone,corners,ice);
    check(p.valid && !p.lifted[4] && !p.lifted[0],"deleted triangles are not raised");
    check(p.height[2]==598,"a corner shared with a live dry triangle still stays");

    std::vector<Triangle> broken=triangles;
    broken[3].corners[1]=static_cast<std::uint16_t>(corners.size());
    check(!plan(broken,corners,ice).valid,"a corner index past the list is refused");
    std::vector<Corner> nan=corners;
    nan[6].z=std::numeric_limits<float>::quiet_NaN();
    check(!plan(triangles,nan,ice).valid,"a corner that is not finite is refused");
    check(!plan(triangles,corners,[](float,float){ return std::optional<float>{std::numeric_limits<float>::infinity()}; }).count,
          "an infinite ice top raises nothing");
    check(plan(std::vector<Triangle>{},std::vector<Corner>{},ice).valid,"an empty navmesh plans to nothing");

    check(ring(5)==1 && ring(7)==2 && ring(3)==0 && ring(1)==-1 && ring(0)==-1,"the ring follows uGridsToLoad");
    check(inRing(0,0,1,-1,1) && !inRing(0,0,2,0,1) && !inRing(0,0,0,0,-1) && inRing(4,4,4,4,0),"cells in the ring");
    for(std::uint32_t grids:{3u,5u,7u,9u}) {
        const int reach=ring(grids);
        check(reach+1<=static_cast<int>(grids/2),"a cell is put back while it is still loaded");
    }
}
