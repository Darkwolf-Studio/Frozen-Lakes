#include "LakeShore.h"
#include <set>
using namespace lake_shore;
int main() {
    for(auto* s:{"MihailWhiteGooseRace","SKYtestGreyGeESE","FarmDuckRace","Swan","FACDuckRace02",
                 "Wild Mallard","Black Swans","Farm_DUCKS_02","actors/Goose/character assets/skeleton.nif",
                 R"(Actors\Farm\Swan\Skeleton.nif)","Skeleton_Duck.nif"})
        if(!waterfowl({nullptr,s},nullptr,nullptr))return 8;
    for(auto* s:{"SkyTESTWolf","Gosling","MongooseRace","DuckHunter","Swanson","GooseberryRace",
                 "DuckHoundRace","actors/Goose/Wolf/character assets/skeleton.nif","","001"})
        if(waterfowl({s},"Duck","Swan"))return 1;
    if(!waterfowl({"ChickenRace"},nullptr,"White Duck") ||
       !waterfowl({"FarmBirdRace"},"FAC_Swan01",nullptr) ||
       waterfowl({"ChickenRace"},"DuckHunter","Chicken") ||
       waterfowl({"NordRace"},"Duck","Duck") || waterfowl({nullptr},nullptr,"Goose"))return 9;
    if(footing(false,true,600,612.f)||footing(true,false,600,612.f)||footing(true,true,600,{})||
       footing(true,true,470,612.f)||footing(true,true,619,612.f)||footing(true,true,600,612.f)!=615.f)return 2;
    auto hole=[](float x,float)->std::optional<float>{if(x<=-1)return {};return 612.f;};
    if(birdFooting(0,0,hole)||birdFooting(-20,0,hole)||birdFooting(15,0,hole)!=612.f)return 3;
    auto ledge=[](float,float y)->std::optional<float>{return y>0?615.f:612.f;};
    auto gap=[](float,float y)->std::optional<float>{return y<0?std::numeric_limits<float>::quiet_NaN():612.f;};
    if(birdFooting(0,0,ledge)||birdFooting(0,0,gap))return 10;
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

