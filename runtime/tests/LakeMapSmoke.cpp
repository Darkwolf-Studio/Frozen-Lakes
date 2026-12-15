#include "LakeModel.h"
#include <fstream>
#include <iostream>
#include <string>
#include <sstream>
#include <map>
#include <set>
using namespace Lake;
int main(int argc,char** argv) {
    if(argc!=2) return 1;
    std::ifstream in(argv[1]); if(!in) return 2;
    struct Body { Heights h; Origins refs; };
    std::map<std::string,Body> worlds;
    std::map<std::string,unsigned> origins;
    unsigned total=0,samples=0,merged=0,shore=0;
    for(std::string line;std::getline(in,line);) {
        if(line.empty() || line[0]=='#') continue;
        std::istringstream s(line); Tile t; float h;
        std::string w="Skyrim.esm|0x3c",ref;
        if(!(s>>t.x>>t.y>>h) || !std::isfinite(h)) return 3;
        if(!(s>>w)) w="Skyrim.esm|0x3c";
        auto& b=worlds[w];
        if(!b.h.emplace(t,h).second) return 4;
        if(s>>ref) {
            auto id=origins.try_emplace(ref,static_cast<unsigned>(origins.size()+1)).first->second;
            b.refs.emplace(t,id);
        }
        ++total;
    }
    for(auto const& [w,b]:worlds) {
        unsigned i=0;
        for(auto const& [hole,z]:b.h) {
            if(i++%91) continue;
            Tile observer{hole.x+10,hole.y-5};
            if(!b.h.contains(observer)) ++shore;
            DamageMap state;
            strike(state,hole,1.5f,1);
            auto actual=cover(b.h,state,observer,2,b.refs);
            std::set<Tile> filled;
            for(auto p:actual) {
                merged+=p.size>1;
                for(int y=0;y<p.size;++y) for(int x=0;x<p.size;++x) {
                    Tile t{p.first.x+x,p.first.y+y};
                    if(!b.h.contains(t)||!filled.insert(t).second||(t==hole && p.size!=1)) return 5;
                }
            }
            for(auto const& [t,h]:b.h) if(distance_to({t,1},observer)<=radius && !filled.contains(t)) return 6;
            ++samples;
        }
    }
    std::cout<<total<<" unique tiles, "<<worlds.size()<<" worlds, "<<samples<<" streaming viewpoints, "
             <<shore<<" on dry land, "<<merged<<" merged shapes, "<<origins.size()<<" placed water sources.\n";
    return total && shore && merged ? 0 : 7;
}
