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
        if(x>=500 && x<1000) return 700.f;
        return {};
    };
    p=plan(triangles,corners,seam);
    check(p.valid && !p.lifted[4] && !p.lifted[5],"a triangle over a seam between two sheets of different height is left as it is");
    check(p.lifted[2] && p.lifted[7],"the triangles wholly on one sheet still rise");
    std::vector<Corner> distant=corners;
    distant[6].x=2e12f;
    check(plan(triangles,distant,ice).valid,"a triangle of any size is judged with a bounded number of points");

    // An obstacle cut while raised: triangle 4 (lifted) keeps its place and
    // two pieces of it are added after the old triangles, with a new corner 12
    // made at the ice top; the original's corners are already back at the bed.
    std::vector<Corner> cutCorners=corners;
    cutCorners.push_back({433,33,612});
    std::vector<Triangle> cut=triangles;
    cut.push_back({{4,6,12},0});
    cut.push_back({{6,5,12},0});
    cut.push_back({{0,2,1},0});
    adopt(cut,cutCorners,triangles.size(),corners.size(),{2,3,4,5,6,7});
    check((cut[10].flags & W) && (cut[11].flags & W),"the pieces a cut added to a lifted triangle are Water again with it");
    check(std::abs(cutCorners[12].z-400.f)<.01f,"a corner a cut added goes back to its parent's bed height");
    check(!(cut[12].flags & W),"a piece that lies in no lifted triangle is left as it is");
    p=plan(cut,cutCorners,ice);
    check(p.valid && p.lifted[10] && p.lifted[11] && p.height[12]==612,"the pieces rise again with the sheet");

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
