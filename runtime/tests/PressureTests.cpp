#include "LakePressure.h"
#include "LakeModel.h"
#include "LakeShock.h"
#include <cmath>
#include <fstream>
#include <iostream>
#include <limits>
#include <sstream>
#include <string>

#define CHECK(e) do { if (!(e)) { std::cerr << "Failed line " << __LINE__ << ": " #e "\n"; return 1; } } while (false)

using Outline = std::vector<Lake::PlanarPoint>;

// Read the nine break shapes for a lake tile from the installed collision manifest.
std::vector<Outline> loadOpenings(const char* path) {
    std::ifstream file(path);
    std::vector<Outline> openings;
    for(std::string line; std::getline(file,line);) {
        std::istringstream row(line);
        int edge,style,bin,mask;
        std::string form,mesh,polygon;
        if(!(row>>edge>>style>>bin>>mask>>form>>mesh>>polygon) || edge!=-1 || style || mask) continue;
        Outline outline;
        std::istringstream vertices(polygon);
        for(std::string pair; std::getline(vertices,pair,';');) {
            std::istringstream xy(pair);
            char comma;
            Lake::PlanarPoint p;
            if(!(xy>>p.x>>comma>>p.y) || comma!=',') return {};
            outline.push_back(p);
        }
        if(outline.size()<3) return {};
        openings.push_back(std::move(outline));
    }
    return openings;
}

int main(int argc,char** argv) {
    using namespace lake_pressure;
    CHECK(walkChance(25)<walkChance(65) && walkChance(65)<walkChance(110));
    CHECK(walkChance(110)==walkChance(1000) && walkChance(-9)==walkChance(0));
    CHECK(landingChance(90,minimumFall-1)==0 && landingChance(90,140)>landingChance(25,140));
    CHECK(landingChance(110,76)>.20f && landingChance(0,76)<.01f);
    CHECK(landingChance(90,250)>landingChance(90,140));
    CHECK(weaponWeight(0,0,0,0,false)==0);
    CHECK(weaponWeight(10,21,10,21,true)==21);
    CHECK(weaponWeight(10,9,10,9,false)==18);
    CHECK(weaponWeight(10,9,11,6,false)==15);
    CHECK(weaponWeight(0,0,11,6,false)==6);

    // Identical distance, including a 1 s hitch, should draw the same number of times.
    for (int frames : {4,20,100,1000}) {
        Tracker track;
        int draws=0;
        auto miss=[&] { ++draws; return .99f; };
        CHECK(track.step(0,0,0,65,0,miss)==Result::none);
        for (int i=1; i<=frames; ++i) {
            const auto x=static_cast<float>(4096.0*i/frames);
            CHECK(track.step(x,0,4.0*i/frames,65,0,miss)==Result::none);
        }
        CHECK(draws==int(4096/stride));
    }
    Tracker track;
    int draws=0;
    auto hit=[&] { ++draws; return 0.0f; };
    track.step(0,0,0,65,0,hit);
    for (int i=1; i<=1000; ++i) {
        CHECK(track.step(static_cast<float>(i%2),0,0.16*i,65,0,hit)==Result::none);
    }
    CHECK(draws==0);
    track.reset();
    track.step(0,0,10,65,0,hit);
    CHECK(track.step(300,0,11,65,0,hit)==Result::none);
    CHECK(track.step(320,0,11.16,65,0,hit)==Result::walk && draws==1);
    // A landing across the stride boundary resolves one contact.
    track.reset();
    track.step(0,0,20,65,0,hit);
    track.step(250,0,21,65,0,hit);
    CHECK(track.step(330,0,21.5,65,140,hit)==Result::landing && draws==2);
    CHECK(track.step(330,0,21.66,65,140,hit)==Result::none && draws==2);
    track.reset();
    CHECK(track.step(1050,0,22,65,160,hit)==Result::landing && draws==3);
    // Teleports, stale/rewound samples and missing support cannot bridge walking distance.
    track.reset(); track.step(0,0,30,65,0,hit); track.step(200,0,30.6,65,0,hit);
    CHECK(track.step(50000,0,30.75,65,0,hit)==Result::none);
    CHECK(track.step(50200,0,31,65,0,hit)==Result::none);
    CHECK(track.step(51080,0,35,65,0,hit)==Result::none);
    CHECK(track.step(51800,0,34,65,0,hit)==Result::none);
    track.reset();
    CHECK(track.step(52500,0,36,65,0,hit)==Result::none);
    CHECK(track.step(std::numeric_limits<float>::quiet_NaN(),0,36.2,65,0,hit)==Result::none);
    CHECK(track.step(60000,0,36.4,65,0,hit)==Result::none && draws==3);
    // Same random result breaks for heavy equipment while a light load holds.
    auto threshold=[] { return .025f; };
    for (float weight : {25.0f, 90.0f}) {
        track.reset(); track.step(0,0,40,weight,0,threshold);
        CHECK(track.step(320,0,41,weight,0,threshold)==(weight>80?Result::walk:Result::none));
    }
    // Stock isolated center opening, local coordinates of FrozenLakes.esp:940.
    // With the shipped TSV supplied, test the best fit over all nine apertures.
    std::vector<Outline> outlines{{{-.38112f,.07336f},{-.27274f,-.07915f},{-.21550f,-.23099f},
        {-.07698f,-.34863f},{.05985f,-.22717f},{.22087f,-.26878f},{.30939f,-.14583f},{.28679f,.01291f},
        {.29415f,.18792f},{.13258f,.25856f},{-.00369f,.32847f},{-.12375f,.25512f},{-.24057f,.19193f}}};
    if(argc>1) { outlines=loadOpenings(argv[1]); CHECK(outlines.size()==9); }
    const auto clearance=[&](float x,float y) {
        float best=-std::numeric_limits<float>::infinity();
        for(const auto& shape:outlines) best=std::max(best,Lake::contourClearance(shape,{x/Lake::spacing,y/Lake::spacing}));
        return best;
    };
    // An earned failure beside the tile seam survives until the moving capsule
    // has room to fall through the mesh. It consumes exactly one random roll.
    constexpr float seam=159.f, capsule=27.f;
    CHECK(clearance(0,seam)<capsule && clearance(0,0)>capsule);
    track.reset(); draws=0;
    track.step(-320,seam,50,90,0,hit);
    CHECK(track.step(0,seam,51,90,0,hit)==Result::walk && draws==1);
    float breakAt=seam;
    while(clearance(0,breakAt)<capsule && breakAt>0.f) {
        track.deferBreak();
        breakAt-=3.f;
        CHECK(track.step(0,breakAt,51+(seam-breakAt)*.01,90,0,hit)==Result::walk);
    }
    CHECK(clearance(0,breakAt)>=capsule && draws==1);
    // At 120 fps this walk advances just half a unit per sample. A single
    // roll at the seam must carry through several motion deadzones.
    track.reset(); draws=0;
    track.step(-320,seam,70,90,0,hit);
    CHECK(track.step(0,seam,71,90,0,hit)==Result::walk);
    track.deferBreak();
    bool opened=false;
    for(int frame=1;frame<=320;++frame) {
        const float y=seam-.5f*frame;
        if(track.step(0,y,71+frame/120.,90,0,hit)!=Result::walk) continue;
        if(clearance(0,y)>=capsule) { opened=true; break; }
        track.deferBreak();
    }
    CHECK(opened && draws==1);
    // A stationary controller can dither instead of reporting identical
    // coordinates. Once settled, resuming motion must earn a fresh roll.
    track.reset(); draws=0;
    track.step(-320,seam,80,90,0,hit);
    CHECK(track.step(0,seam,81,90,0,hit)==Result::walk);
    track.deferBreak();
    for(int i=1;i<=120;++i)
        CHECK(track.step((i%2?.25f:-.25f),seam,81+i/120.,90,0,hit)==Result::none);
    CHECK(track.step(4,seam-4,82.1,90,0,hit)==Result::none && draws==1);
    for(int interrupted : {0,1,2}) {
        track.reset(); draws=0;
        track.step(-320,seam,60,90,0,hit);
        CHECK(track.step(0,seam,61,90,0,hit)==Result::walk);
        track.deferBreak();
        if(interrupted==0) CHECK(track.step(0,seam,61.1,90,0,hit)==Result::none); // stopped
        if(interrupted==1) track.reset(); // left ice for shore, swam, or unloaded
        if(interrupted==2) CHECK(track.step(50000,0,61.1,90,0,hit)==Result::none); // teleported
        CHECK(track.step(interrupted==2?50005.f:0.f,seam-4,61.3,90,0,hit)==Result::none);
        CHECK(draws==1);
    }
    // A near-player cover asks for fine cells but its old collider can still
    // be live while a neighbor streams. Never discard that neighbor's support.
    const Lake::Tile feet{-1,3};
    Lake::Heights levels;
    for(int y=0;y<8;++y) for(int x=-8;x<0;++x) levels.emplace(Lake::Tile{x,y},100.f);
    auto desired=Lake::cover(levels,{},feet,10.);
    CHECK(desired.size()==64 && std::ranges::all_of(desired,[](Lake::Patch p){return p.size==1;}));
    for(int span : {2,4,8}) {
        const Lake::Patch old{{Lake::floor_multiple(feet.x,span),Lake::floor_multiple(feet.y,span)},span};
        const Lake::Tile missing=old.first;
        auto coarseActive=[&](Lake::Patch p){return p==old;};
        CHECK(!Lake::pressureHandoffReady(feet,coarseActive,[](auto){return false;},
                                            [&](Lake::Tile t){return t!=missing;}));
        CHECK(!Lake::pressureHandoffReady(feet,[](auto){return false;},coarseActive,[](auto){return true;}));
        CHECK(Lake::pressureHandoffReady(feet,coarseActive,[](auto){return false;},
                                           [&](Lake::Tile t){return t!=feet;}));
    }
    // A held lightning beam fractures at the genuine contact once. Its repeats
    // never open ice, refresh the repair timer, or change the fracture position.
    const Lake::Tile struck{-3,6};
    const Lake::PlanarPoint point{-3*320.f+116,6*320.f-110};
    Lake::DamageMap damage;
    CHECK(Lake::shockFracture(damage,struck,100,2,point));
    const auto fracture=damage.at(struck);
    CHECK(fracture.crack && fracture.until==0 && Lake::cracked(damage,struck,100));
    for(int i=0;i<160;++i)
        CHECK(!Lake::shockFracture(damage,struck,100.1+i*.001,4,{-960,1920}));
    CHECK(damage.at(struck).at==100 && !Lake::open(damage,struck,100.5));
    const float centerX=(struck.x+fracture.crack->u/255.f-.5f)*320.f;
    const float centerY=(struck.y+.5f-fracture.crack->v/255.f)*320.f;
    CHECK(std::abs(point.x-centerX)<.64f && std::abs(point.y-centerY)<.64f);
    CHECK(Lake::weakAtFoot(damage,struck,100,centerX-107.9f,centerY));
    CHECK(!Lake::weakAtFoot(damage,struck,100,centerX-108.1f,centerY));
    CHECK(!Lake::weakAtFoot(damage,struck,100,-960-150,1920+150));
    CHECK(!Lake::weakAtFoot(damage,{-2,6},100,-960+161,centerY));
    CHECK(!Lake::weakAtFoot(damage,struck,104,point.x,point.y));
    damage.at(struck).crack.reset(); // A legacy decal renders at tile center.
    CHECK(Lake::weakAtFoot(damage,struck,100,-960,1920));
    CHECK(!Lake::weakAtFoot(damage,struck,100,-815,2065));
    CHECK(Lake::strike(damage,struck,1.f,101,4,1));
    CHECK(!Lake::shockFracture(damage,struck,102,2,point));
    CHECK(damage.at(struck).style==1 && damage.at(struck).until==119 && !Lake::weakAtFoot(damage,struck,102,point.x,point.y));
    CHECK(Lake::shockFracture(damage,struck,120,2,point));

    lake_shock::Contacts pulses;
    CHECK(pulses.admit(1,9,struck,1.));
    for(int i=1;i<45;++i) CHECK(!pulses.admit(1,9,struck,1.+i*.01));
    CHECK(pulses.admit(1,9,{-2,6},1.2)); // swept onto another sheet
    CHECK(pulses.admit(1,9,struck,1.5) && pulses.admit(1,10,struck,1.6));
    CHECK(pulses.admit(2,10,struck,1.65));
    CHECK(lake_shock::endpointMatches(500,500.f/503.f));
    CHECK(!lake_shock::endpointMatches(500,.6f)); // wall or actor before endpoint
    CHECK(!lake_shock::endpointMatches(500,std::numeric_limits<float>::quiet_NaN()));

    // A short crossing of the fracture can break under armor. The exact same
    // draw and walking distance on undamaged ice never spend a full stride.
    for(bool weak : {false,true}) {
        track.reset(); draws=0;
        auto roll=[&]{++draws;return .2f;};
        track.step(0,0,90,101,0,roll);
        track.step(8,0,90.1,101,0,roll,weak);
        for(int i=1;i<120;++i) CHECK(track.step(8,0,90.1+i/120.,101,0,roll,weak)==Result::none);
        CHECK(draws==0);
        CHECK(track.step(40,0,91.2,101,0,roll,weak)==(weak?Result::walk:Result::none));
        CHECK(draws==int(weak));
        if(weak) {
            track.deferBreak();
            CHECK(track.step(50,0,91.3,101,0,roll,false)==Result::none);
        }
    }
    CHECK(landingChance(85,76,true)>.65 && landingChance(85,76,false)<.2);
    CHECK(walkChance(100,true)>walkChance(10,true) && walkChance(10,true)>walkChance(10,false));
    std::cout<<"Walking, jump landings, gear, stationary contact and physical aperture clearance passed ("
             <<outlines.size()<<" opening contours). Shock impacts, crack locality and weakened footing passed.\n";
}
