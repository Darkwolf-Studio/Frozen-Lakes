#include "LakeSeason.h"
#include <filesystem>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

using namespace Lake;

static void check(bool ok, const char* message) {
    if (!ok) {
        std::cerr << message << '\n';
        std::exit(1);
    }
}

static Heights ilinalta(const char* path) {
    std::ifstream input(path);
    check(input.is_open(), "Expected FrozenLakes.tsv");
    Heights lake;
    for (std::string line; std::getline(input,line);) {
        if (line.empty() || line.front()=='#') continue;
        std::istringstream row(line);
        Tile t;
        float level;
        std::string world;
        check(bool(row>>t.x>>t.y>>level>>world), "Invalid tile record");
        if (level==600.f && (world=="Skyrim.esm|0x3C" || world=="Skyrim.esm|0x3c"))
            check(lake.emplace(t,level).second, "Duplicate lake tile");
    }
    check(lake.size()==4684, "Unexpected Lake Ilinalta map");
    return lake;
}

// Exercise both the dry-bank and all-wet limits. Only the game can decide
// which shallow corners pass its terrain and water checks on a given visit.
static Splits wetBanks(Heights& lake,const std::filesystem::path& directory) {
    std::ifstream edges(directory/"FrozenLakeEdges.tsv");
    check(edges.is_open(),"Expected the outlet map beside FrozenLakes.tsv");
    std::unordered_set<Tile,TileHash> outlets;
    for(std::string line;std::getline(edges,line);) {
        if(line.empty() || line.front()=='#') continue;
        std::istringstream row(line);
        std::string world;
        Tile t;
        check(bool(row>>world>>t.x>>t.y),"Invalid outlet");
        if(world=="Skyrim.esm|0x3C" || world=="Skyrim.esm|0x3c") outlets.insert(t);
    }
    std::vector<lake_season::Cell> cells;
    lake_season::Bounds bounds;
    for(const auto& [t,z]:lake) { cells.push_back({t,0}); bounds.include(t); }
    const auto banks=lake_season::bankCorners(cells,[&](Tile t) {
        if(lake.contains(t) || bounds.distance(t)>0) return true;
        for(int y=-1;y<=1;++y) for(int x=-1;x<=1;++x)
            if(outlets.contains({t.x+x,t.y+y})) return true;
        return false;
    });
    check(banks.size()==166,"Unexpected bank survey");
    Splits isolated;
    auto separate=[&](Tile t) {
        for(int n:{2,4,8}) isolated.insert({{floor_multiple(t.x,n),floor_multiple(t.y,n)},n});
    };
    for(Tile t:outlets) separate(t);
    for(const auto& [t,bank]:banks) {
        lake.emplace(t,600.f);
        if(bank.footprint({0,256})!=15) separate(t);
    }
    return isolated;
}

struct Route {
    const Heights& lake;
    Splits isolated;
    DamageMap damage;
    struct Plan {
        Splits previous;
        unsigned created{}, retired{};
    } baseline, history;

    void visit(Tile at) {
        for (Plan* plan : {&baseline,&history}) {
            const auto patches=plan==&history ?
                cover(lake,damage,at,12.,{},isolated,{},plan->previous) :
                cover(lake,damage,at,12.,{},isolated,{});
            std::unordered_set<Tile,TileHash> filled;
            for (Patch p : patches) {
                check(!isolated.contains(p),"Merged across a shore or outlet");
                check(p.size==1 || p.size==2 || p.size==4 || p.size==8, "Invalid patch size");
                check(p.size==1 || distance_to(p,at)>5, "Coarse patch under the player");
                for (int y=0;y<p.size;++y) for (int x=0;x<p.size;++x) {
                    Tile t{p.first.x+x,p.first.y+y};
                    check(lake.contains(t) && filled.insert(t).second, "Extra or overlapping ice");
                    check(p.size==1 || (!open(damage,t,12.) && !cracked(damage,t,12.)),
                          "Merged across a hole or fracture");
                }
            }
            for (const auto& [t,z] : lake)
                check(distance_to({t,1},at)>radius || filled.contains(t), "Missing local ice");

            // Count changes between consecutive plans, excluding initial placement.
            Splits next(patches.begin(),patches.end());
            if (!plan->previous.empty()) {
                for (Patch p : next) plan->created += !plan->previous.contains(p);
                for (Patch p : plan->previous) plan->retired += !next.contains(p);
            }
            plan->previous.swap(next);
        }
    }

    void totals(const char* name) const {
        std::cout << name << " creates/retires, baseline " << baseline.created << '/' << baseline.retired
                  << ", history " << history.created << '/' << history.retired << '\n';
    }
};

int main(int argc, char** argv) {
    check(argc==2, "Usage: IlinaltaTests FrozenLakes.tsv");
    const auto lake=ilinalta(argv[1]);
    Route east{lake}, mill{lake}, boundary{lake};
    // Two exterior cells share one fine tile at the western edge of Ilinalta's Deep.
    const Tile origin{-101,-147}, west{axis(-28673.f),axis(-49153.f)}, eastSide{axis(-28671.f),axis(-49153.f)};
    check(west==eastSide && lake.contains(west), "Expected a shared boundary tile");
    for (Tile t : {origin,Tile{-91,-152},west,eastSide,Tile{-84,-160},eastSide,west,origin})
        east.visit(t);
    east.totals("Ilinalta's Deep");

    const Tile hole{axis(-38749.f),axis(-52275.f)}, scar{hole.x+1,hole.y};
    for (Tile t : {origin,Tile{-109,-147},Tile{-120,-159},hole}) mill.visit(t);
    check(lake.contains(hole) && lake.contains(scar), "Missing damage locations");
    check(strike(mill.damage,hole,1.f,12.,contactBin(hole,-38749.f,-52275.f)) &&
          !strike(mill.damage,scar,.5f,12.) && cracked(mill.damage,scar,12.), "Expected a hole and a fracture");
    for (Tile t : {hole,Tile{-124,-172},Tile{-127,-177},Tile{-131,-182},hole,origin}) mill.visit(t);
    // Detour north of the mill through the entirely dry exterior cell (-10,-11).
    for (const auto& [t,z] : lake)
        check(std::floor(t.x*spacing/4096.f)!=-10 || std::floor(t.y*spacing/4096.f)!=-11, "Ice in a dry cell");
    for (Tile t : {Tile{-120,-159},Tile{-121,-146},Tile{-122,-134},hole}) mill.visit(t);
    mill.totals("Half-Moon Mill");

    auto wet=lake;
    auto isolated=wetBanks(wet,std::filesystem::path(argv[1]).parent_path());
    Route shore{wet,isolated};
    shore.damage=mill.damage;
    for(Tile t:{origin,west,eastSide,Tile{-84,-160},west,hole,Tile{-131,-182},hole,origin}) shore.visit(t);
    shore.totals("Ilinalta with 166 wet corners");

    boundary.visit(west);
    for (int i=0;i<20;++i) boundary.visit({west.x+1-i%2,west.y});
    boundary.totals("Tile boundary");
    check(boundary.history.created+boundary.history.retired < boundary.baseline.created+boundary.baseline.retired,
          "Repeated tile crossings did not reduce patch turnover");
}
