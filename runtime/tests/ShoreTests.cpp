#include "LakeShore.h"
#include "FrozenWater/WaterTechnique.h"
#include <memory>
#include <set>
#include <string_view>
using namespace lake_shore;

namespace {
    struct Actor;
    struct Handle {
        using native_handle_type=unsigned;
        std::weak_ptr<Actor> actor;
        unsigned key;
        auto get() const {return actor.lock();}
        auto native_handle() const {return key;}
        explicit operator bool() const {return key!=0;}
    };
    struct Actor:std::enable_shared_from_this<Actor> {
        const char* race;
        unsigned key;
        int handles{},cell=1;
        Actor(const char* r,unsigned id):race(r),key(id){}
        Handle GetHandle() {++handles;return {weak_from_this(),key};}
    };
    bool shoreActors() {
        BirdHandles<Handle> birds;
        auto match=[](Actor* actor){return actor->cell>0 && waterfowl({actor->race},"Duck","Goose");};
        auto elk=std::make_shared<Actor>("ElkRace",1);
        auto duck=std::make_shared<Actor>("MallardRace",2);
        auto invalid=std::make_shared<Actor>("SwanRace",0);
        std::vector<unsigned> visited;
        auto check=[&] {
            visited.clear();
            birds.visit(match,[&](Actor*,unsigned key){visited.push_back(key);});
        };
        birds.observe(elk.get(),match);
        birds.observe(invalid.get(),match);
        birds.observe(duck.get(),match);
        birds.observe(duck.get(),match);
        check();
        if(elk->handles || visited!=std::vector<unsigned>{2})return false;
        duck->cell=2;  // Movement between loaded lake cells keeps the same live actor.
        check();
        if(visited!=std::vector<unsigned>{2})return false;
        duck->race="ElkRace";
        check();
        if(!visited.empty())return false;
        duck->race="DuckRace";
        check();
        if(!visited.empty())return false;
        birds.observe(duck.get(),match);
        duck->cell=0;
        check();
        if(!visited.empty())return false;
        duck->cell=1;
        birds.observe(duck.get(),match);
        birds.clear();
        check();
        if(!visited.empty())return false;
        birds.observe(duck.get(),match);
        duck.reset();
        check();
        return visited.empty();
    }
}

int main() {
    // An ENB proxy can coexist with the standalone shader. Either shader
    // framework must own lighting exclusively even when both are present.
    for (unsigned mask = 0; mask < 8; ++mask) {
        const auto loaded = [mask](std::wstring_view name) {
            return ((mask & 1) && name == L"CommunityShaders.dll") ||
                   ((mask & 2) && name == L"OpenShaders.dll") ||
                   ((mask & 4) && name == L"d3d11.dll");
        };
        if (WaterTechnique::ExternalRenderer(loaded) != ((mask & 3) != 0)) return 110;
    }
    {
        WaterTechnique::ShoreBounds bounds;
        if (bounds.Intersects(0, 0, 0, 5000)) return 101;
        bounds.Add(-6, -13, 600.f);
        bounds.Add(-4, -13, 1800.f);
        // A patch over either cell must intersect that cell's own elevation.
        if (!bounds.Intersects(-23360, -49570, 630, 1) ||
            bounds.Intersects(-23360, -49570, 1800, 50) ||
            bounds.Intersects(-14500, -49570, 600, 50) ||
            bounds.Intersects(-18432, -49570, 600, 1000)) return 102;
        if (!bounds.Intersects(-20480 + 64, -49152, 675 + 64, 64) ||
            !bounds.Intersects(-24576, -53248 - 64, 555 - 64, 64) ||
            !bounds.Intersects(-18432, -49570, 600, 2048)) return 103;
        // A whole camera grid, including the last corner, and a subsequent thaw.
        bounds.count = 0;
        for(int y=-2;y<=2;++y)
            for(int x=-2;x<=2;++x)
                bounds.Add(x,y,1000.f*x+200.f*y);
        if (bounds.count!=25 || !bounds.Intersects(12287,12287,2400,0)) return 104;
        bounds.count=0;
        if (bounds.Intersects(12287,12287,2400,0)) return 105;
    }
    {
        using Piece = std::array<std::array<float, 4>, 5>;
        WaterTechnique::LastUpload<Piece> cache;
        Piece sheet{};
        unsigned writes = 0;
        auto upload = [&] { ++writes; return true; };
        for(int i=0;i<100;++i) if(!cache.Store(sheet,upload)) return 91;
        if(writes!=1) return 92;
        sheet.back()[3]=124.f;
        if(!cache.Store(sheet,upload) || writes!=2) return 93;
        sheet[0]={1.f,-200.f,32.f,0.f};
        if(cache.Store(sheet,[]{return false;})) return 94;
        if(!cache.Store(sheet,upload) || writes!=3) return 95;
        sheet[0][1]+=1.f;
        if(!cache.Store(sheet,upload) || writes!=4) return 96;
        if(!cache.Store(Piece{},upload) || writes!=5) return 97;
    }
    WaterTechnique::ShoreVisibility bank;
    if (bank.Coverage(20000)!=0.0f) return 80;
    bank.Seen(20000);
    bank.Seen(20500);
    if (bank.Coverage(20000)!=0.0f || bank.Coverage(21000)!=0.5f || bank.Coverage(22000)!=1.0f) return 81;
    if (bank.Coverage(28500)!=1.0f || bank.Coverage(29500)!=0.5f) return 82;
    bank.Seen(29500);
    if (bank.Coverage(29500)!=0.5f || bank.Coverage(30500)!=1.0f || bank.Coverage(39500)!=0.0f) return 83;
    bank.Seen(41000);
    if (bank.Coverage(41000)!=0.0f || bank.Coverage(42000)!=0.5f) return 84;
    if(!shoreActors())return 11;
    int probes=0;
    auto solid=[&] { ++probes; return true; };
    auto absent=[&] { ++probes; return false; };
    for(int i=0;i<32;++i) {
        if(!acceptsLiveIce(Use::wheel,false,absent) ||
           acceptsLiveIce(Use::footing,false,solid) || probes!=0)return 12;
    }
    for(auto use:{Use::wheel,Use::footing}) {
        if(!acceptsLiveIce(use,true,solid) || acceptsLiveIce(use,true,absent))return 13;
    }
    if(probes!=4)return 14;
    if(!acceptsLiveIce(Use::path,false,solid) || acceptsLiveIce(Use::path,false,absent) || probes!=6)return 15;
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

