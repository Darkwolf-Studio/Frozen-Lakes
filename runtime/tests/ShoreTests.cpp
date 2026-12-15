#include "LakeShore.h"
#include <set>
using namespace lake_shore;
int main() {
    if(!gooseName("MihailWhiteGooseRace")||!gooseName("SKYtestGreyGeESE")||
       gooseName("SkyTESTWolf")||gooseName("Swan")||gooseName("Gosling"))return 1;
    if(footing(false,true,600,612.f)||footing(true,false,600,612.f)||footing(true,true,600,{})||
       footing(true,true,470,612.f)||footing(true,true,619,612.f)||footing(true,true,600,612.f)!=615.f)return 2;
    auto hole=[](float x,float)->std::optional<float>{if(x<=-1)return {};return 612.f;};
    if(gooseFooting(0,0,hole)||gooseFooting(-20,0,hole)||gooseFooting(15,0,hole)!=612.f)return 3;
    auto sheet=[](Lake::Tile t,Lake::Patch p)->SampleResult{
        if(t!=Lake::Tile{-131,-182})return {};
        if(p.size==4 && p.first==Lake::Tile{-132,-184})return {true,612.f};
        return {};
    };
    if(surfaceAt(-41838,-58355,sheet)!=612.f||surfaceAt(0,0,sheet))return 4;
    if(surfaceAt(-41838,-58355,[&](Lake::Tile t,Lake::Patch p)->SampleResult {
        return p.size==1?SampleResult{true,{}}:sheet(t,p);
    }))return 5;
    std::set<Lake::Tile> cells;
    shoreCells({-131,-182},[&](auto t){cells.insert(t);});
    if(!cells.contains({-11,-15})||!cells.contains({-10,-15})||cells.size()>4)return 6;
    if(surfaceAt(std::numeric_limits<float>::quiet_NaN(),0,sheet))return 7;
}

