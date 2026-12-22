#include "LakeModel.h"
#include "DistantHandoff.h"
#include <set>
#include <cstring>
using namespace Lake;
int main() {
    Heights h;
    for(int y=-16;y<32;++y)for(int x=-16;x<32;++x) h[{x,y}]=(x<0?42.f:48.f);
    h.erase({18,9});
    DamageMap damage;
    if (strike(damage,{15,8},.48f,100) || !strike(damage,{15,8},.55f,100.01)) return 1;
    if (!open(damage,{15,8},117.99) || open(damage,{15,8},119.0)) return 2;
    auto patches=cover(h,damage,{0,0},101);
    std::set<Tile> represented;
    bool coarse=false;
    for (auto p:patches) {
        coarse|=p.size>1;
        for (int y=0;y<p.size;++y) for (int x=0;x<p.size;++x) {
            Tile t{p.first.x+x,p.first.y+y};
            if (!represented.insert(t).second || !h.contains(t) || (t==Tile{15,8} && p.size!=1) || h.at(t)!=h.at(p.first)) return 3;
        }
        if(distance_to(p,{0,0})<=5 && p.size!=1) return 4;
    }
    for(const auto& [t,z] : h) if(distance_to({t,1},{0,0})<=radius && !represented.contains(t)) return 5;
    if (!coarse || !represented.contains({0,0}) || axis(-161.f)!=-1 || axis(-159.f)!=0) return 6;
    // Ilinalta has a Z=600 water plane. Every scale must put both the visual
    // surface and the compressed Havok triangles above water at the same level.
    for(int n:{1,2,4,8,16}) {
        const float s=.5f*n;
        const float origin=origin_z(600.f,n);
        const float render=origin+32.098999f*s;
        const float collision=origin+.459f*(320.f/4.572f)*s;
        if(surface_z(600.f)!=612.f || std::abs(render-612.f)>.001f ||
           std::abs(collision-render)>.25f || collision<=600.f) return 7;
    }
    if (!strike(damage,{0,0},1.2f,100.0) || open(damage,{1,0},100.0)) return 8;
    Tile weakened{18,8};
    if(strike(damage,weakened,.48f,103) || !cracked(damage,weakened,103) || cracked(damage,weakened,108)) return 9;
    for(auto p:cover(h,damage,{0,0},103)) if(covers(p,weakened) && p.size!=1) return 10;
    Patch old{{0,0},2};
    std::vector<Patch> replacement{{{0,0},1},{{0,1},1},{{1,0},1},{{1,1},1}};
    if(mayRetire(old,replacement,{},101,[](Patch p){return p.first!=Tile{0,1};})) return 11;
    if(!mayRetire(old,replacement,{},101,[](Patch){return true;})) return 12;
    if(mayRetire(old,replacement,damage,101,[](Patch){return false;}) ||
       !mayRetire(old,replacement,damage,101,[](Patch p){return p.first==Tile{0,0};})) return 13;
    Saved disk{0x3c,15,8,damage[{15,8}].stress,damage[{15,8}].at,damage[{15,8}].until};
    unsigned char bytes[sizeof(Saved)]; std::memcpy(bytes,&disk,sizeof(disk));
    Saved restored{};std::memcpy(&restored,bytes,sizeof(restored));
    if(!valid(restored)) return 14;
    DamageMap reopened{{{restored.x,restored.y},{restored.stress,restored.at,restored.until}}};
    if(!open(reopened,{15,8},115) || open(reopened,{15,8},120) || open(reopened,{15,9},115)) return 15;
    restored.until=std::numeric_limits<double>::quiet_NaN();
    if(valid(restored)) return 16;
    Origins placed{{{20,20},0x1234}};
    for(auto p:cover(h,{}, {0,0},103,placed)) if(covers(p,{20,20}) && p.size!=1) return 17;
    if(extra_force(.52f,.52f)!=0.f || extra_force(1.05f,.52f)!=0.f ||
       strike(damage,{9,5},.52f,123) || !strike(damage,{9,5},extra_force(.52f,1.05f),123)) return 18;
    auto cornerOnly=[](float x,float y){return x==130.f && y==-130.f;};
    if(!submerged(1,cornerOnly) || submerged(2,cornerOnly)) return 19;
    if(submerged(1,[](float,float){return false;}) || !submerged(8,[](float,float){return true;})) return 20;
    auto dryCenter=[](float x,float y){return x!=0.f || y!=0.f;};
    if(!submerged(1,dryCenter) || submerged(4,dryCenter)) return 21;
    if(!within_placed_water(650,0,.78539816f,1) || within_placed_water(650,0,0,1) ||
       within_placed_water(500,500,.78539816f,1) || within_placed_water(1,1,0,0)) return 22;
    struct Point { float x,y,z; };
    DamageMap encounters;
    if(strike(encounters,{0,0},.55f,0) || !strike(encounters,{0,0},.55f,.012)) return 26;
    for(int i=0;i<4;++i) if(strike(encounters,{1,0},.28f,.002*i)!=(i==3)) return 27;
    if(!open(encounters,{1,0},17.99) || open(encounters,{2,0},.1)) return 28;
    if(contactBin({-2,3},-2*spacing-159,3*spacing+159)!=6 || contactBin({2,3},2*spacing,3*spacing)!=4) return 31;
    SavedV2 legacy{};
    std::memcpy(&legacy,&disk,sizeof(disk));
    if(legacy.bin!=4 || legacy.style!=0 || legacy.base.until!=disk.until) return 32;
    if(!strike(encounters,{2,1},1.f,2,8,1) || encounters.at({2,1}).bin!=8 || encounters.at({2,1}).style!=1) return 33;
    const std::vector<PlanarPoint> aperture{{-.4f,-.2f},{.2f,-.3f},{.3f,.2f},{-.1f,.1f},{-.35f,.3f}};
    if(!insideContour(aperture,0,0) || insideContour(aperture,.45f,.45f) || insideContour(aperture,-.10f,.23f)) return 34;
    // Ilinalta forward cast: the old hand cone heated the player's own tile
    // (-133,-169), while the on-screen stream landed to the east and north.
    const Point boots{-42582.f,-54136.f,612.f}, spot{-42168.f,-53885.f,612.f};
    const Patch east{{-132,-168},1}, underfoot{{-133,-169},1}, merged{{-134,-170},4};
    auto tile=projectileTile(east,spot);
    if(!tile || *tile!=east.first || projectileTile(east,boots) || projectileTile(underfoot,spot)) return 35;
    if(projectileTile(merged,spot)!=tile || contactBin(*tile,spot.x,spot.y)!=2) return 36;
    if(projectileTile(merged,Point{NAN,0,0}) || projectileTile(merged,Point{spot.x,spot.y,NAN})) return 37;
    DamageMap heat;
    for(int i=0;i<4;++i) if (strike(heat,*tile,.32f,12.0+i*.001,contactBin(*tile,spot.x,spot.y),1)!=(i==3)) return 38;
    if(heat.contains(underfoot.first) || heat.size()!=1 || heat.at(*tile).style!=1) return 39;
    struct FlameHit { Point point; };
    FlameFootprint<FlameHit> focused;
    auto sample=[&](float x,float y,double at){return focused.sample({{x,y,612}},at);};
    // A traveling stream previously pooled contacts 214 units apart within a tile.
    if(sample(-42356,-53978,0)!=1 || sample(-42265,-53925,.37)!=1 ||
       sample(-42258,-53957,.74)!=2 || sample(-42147,-53934,1.11)!=1) return 40;
    // A later cast starts cold. Actual close aim needs the same dwell as distant aim.
    for(int cast=0;cast<2;++cast) {
        const double start=3.0+cast*3;
        if(sample(-42458,-54019,start)!=1 || sample(-42441,-54004,start+.35)!=2 ||
           sample(-42450,-54022,start+.72)!=3) return 41;
    }
    if(sample(-42445,-54018,7.07)!=4) return 42;
    // A stable stream can jitter across a grid edge and still melt one footprint.
    if(sample(-42147,-53905,9)!=1 || sample(-42150,-53908,9.01)!=0 ||
       sample(-42147,-53934,9.34)!=2 || sample(-42117,-53896,9.72)!=3 ||
       sample(-42104,-53903,10.13)!=4) return 43;
    const std::vector<PlanarPoint> square{{-.25f,-.25f},{.25f,-.25f},{.25f,.25f},{-.25f,.25f}};
    if(std::abs(contourClearance(square,{0,0})-80.f)>.001f ||
       std::abs(contourClearance(square,{.2625f,0})+4.f)>.001f) return 44;
    // An aperture off the tile's middle, as the corner bins are: the bound
    // finds its clearance and never falls under the true one.
    const std::vector<PlanarPoint> corner{{-.4f,-.4f},{-.1f,-.4f},{-.1f,-.1f},{-.4f,-.1f}};
    const float cornerTrue=contourClearance(corner,{-.25f,-.25f});
    if(std::abs(cornerTrue-48.f)>.01f || clearanceBound(corner)<cornerTrue ||
       clearanceBound(corner)>cornerTrue+spacing*std::sqrt(.5f)/32+.01f) return 104;
    if(clearanceBound({{0,0},{1,0}})>-1e30f) return 105;
    // A baked Ilinalta chunk (-112,-176) takes 29 clipped draws when a
    // single tile transfers to walkable ice. Exercise the six-draw timer budget.
    using Handoff=distant_ice::ChunkHandoff<int,int>;
    Handoff chunk;
    std::set<int> shown{0};
    auto attach=[&](int mesh){shown.insert(mesh);};
    auto detach=[&](int mesh){shown.erase(mesh);};
    chunk.wanted={{0,600.f}}; chunk.visible={{0,{0,600.f}}};
    Handoff::Plan clipped;
    for(int k=1;k<=29;++k) clipped.emplace(k,600.f);
    chunk.plan(clipped);
    for(int k=1;k<=29;++k) {
        if(!chunk.needs(k,600.f)) return 45;
        chunk.stage(k,Handoff::Mesh{k,600.f});
        if(k==6) chunk.plan(clipped); // Refresh while the chunk is still loading.
        if(chunk.commit(attach,detach)!=(k==29)) return 46;
        if(k<29 && shown!=std::set<int>{0}) return 47;
    }
    if(shown.size()!=29 || shown.contains(0) || !chunk.settled) return 48;
    // Reverse direction mid-handoff. Drop obsolete partial work and avoid
    // rebuilding already displayed meshes; replan heights as well as keys.
    chunk.plan({{99,612.f},{100,610.f}});
    chunk.stage(99,Handoff::Mesh{99,612.f});
    chunk.plan({{1,600.f},{99,620.f}});
    if(!chunk.staged.empty() || !chunk.needs(99,620.f) || chunk.needs(1,600.f)) return 49;
    chunk.stage(99,Handoff::Mesh{99,620.f});
    if(!chunk.commit(attach,detach) || shown!=std::set<int>{1,99}) return 50;
    chunk.plan({});
    if(!chunk.commit(attach,detach) || !shown.empty()) return 51;
    auto samples=[](float x,float y,float& z) { z=700.f; return x!=0 || y!=0; };
    if(!visibleLakeTerrain(600.f,samples) ||
       visibleLakeTerrain(600.f,[](float,float,float& z){z=700.f;return true;}) ||
       !visibleLakeTerrain(600.f,[](float x,float,float& z){z=x<0?520.f:710.f;return true;})) return 52;
    // A shallow shelf along a single outer side must be present in both
    // collidable and distant ice. The dry center alone cannot decide.
    for(int side=0;side<4;++side) {
        auto bank=[&](float x,float y,float& z) {
            const float d[]={x,y,-x,-y};
            z=d[side]==160.f && d[(side+1)%4]==80.f ? 609.f : 645.f;
            return true;
        };
        if(!visibleLakeTerrain(600.f,bank) || !lakeTerrain(600.f,1,false,bank) ||
            lakeTerrain(600.f,2,false,bank)) return 101;
    }
    // A LAND triangle can expose only a narrow sliver at a grid vertex.
    auto sliver=[](float x,float y,float& z) {
        z=610.f+std::abs(x-64.f)+std::abs(y-160.f);
        return true;
    };
    if(!lakeTerrain(600.f,1,false,sliver) || !visibleLakeTerrain(600.f,sliver) ||
       lakeTerrain(600.f,2,false,sliver)) return 103;
    auto dry=[](float,float,float& z) { z=612.f; return true; };
    auto missing=[](float,float,float&) { return false; };
    if(lakeTerrain(600.f,1,false,dry) || visibleLakeTerrain(600.f,dry) ||
       lakeTerrain(600.f,1,false,missing) || !visibleLakeTerrain(600.f,missing)) return 102;
    // One genuine contact is one roll. Intact ice always cracks on a normal
    // swing, including a zero roll. The aperture uses the later breaking hit.
    const Tile sheet{-12,3};
    const PlanarPoint nw{sheet.x*spacing-152, sheet.y*spacing+139};
    const PlanarPoint se{sheet.x*spacing+140, sheet.y*spacing-130};
    DamageMap strikes;
    if(weaponStrike(strikes,sheet,false,0.,6,nw,0.f)!=WeaponResult::cracked ||
       open(strikes,sheet,0.) || !cracked(strikes,sheet,3.) || cracked(strikes,sheet,3.1)) return 53;
    auto mark=crackMark(strikes,sheet);
    if(!mark || std::abs((mark->u/255.-.5)*spacing+152)>.63 ||
       std::abs((.5-mark->v/255.)*spacing-139)>.63) return 54;
    SavedV2 row{};
    row.base.world=0x3c; row.base.x=sheet.x; row.base.y=sheet.y;
    packDamage(row,strikes.at(sheet));
    strikes.clear(); strikes[sheet]=restoreDamage(row);
    if(!valid(row.base) || !cracked(strikes,sheet,2.) || !crackMark(strikes,sheet) ||
       crackMark(strikes,sheet)->u!=mark->u || crackMark(strikes,sheet)->v!=mark->v) return 55;
    if(weaponStrike(strikes,sheet,false,2.,2,se,.45f)!=WeaponResult::cracked ||
       crackMark(strikes,sheet)->u!=mark->u || !cracked(strikes,sheet,4.5)) return 56;
    if(weaponStrike(strikes,sheet,false,2.01,2,se,.449f)!=WeaponResult::opened ||
       strikes.at(sheet).style!=0 || strikes.at(sheet).bin!=2 || crackMark(strikes,sheet) ||
       !open(strikes,sheet,20.) || open(strikes,sheet,20.02)) return 57;
    if(weaponStrike(strikes,sheet,true,4.,2,se,.99f)!=WeaponResult::ignored ||
       weaponStrike(strikes,sheet,true,21.,2,se,.99f)!=WeaponResult::opened) return 58;
    const Tile other{1,1};
    const PlanarPoint mid{spacing,spacing};
    if(weaponStrike(strikes,other,true,0.,4,mid,1.f)!=WeaponResult::opened ||
       !open(strikes,other,17.99) || open(strikes,other,18.0)) return 59;
    DamageMap healed;
    if(weaponStrike(healed,other,false,0,4,mid,.2f)!=WeaponResult::cracked ||
       weaponStrike(healed,other,false,4,4,mid,0.f)!=WeaponResult::cracked) return 60;
    SavedV2 historical{{0x3c,0,0,.57f,4.,0.},4,0};
    auto oldDamage=restoreDamage(historical);
    if(oldDamage.crack || oldDamage.stress!=.57f || oldDamage.at!=4.) return 61;
    if(weaponStrike(healed,{3,6},false,3,20,mid,0)!=WeaponResult::ignored ||
       weaponStrike(healed,{3,6},false,3,4,{NAN,0},0)!=WeaponResult::ignored ||
       healed.contains({3,6})) return 62;
    // A refrozen hole: a square opening a third of the tile wide, off centre,
    // becomes a disc of the same area round its centroid in world units.
    const std::vector<PlanarPoint> third{{0.f,0.f},{1.f/3,0.f},{1.f/3,1.f/3},{0.f,1.f/3}};
    const auto disc=refrozenDisc(third,{2,-1},30.);
    if(!disc || disc->at!=30. || std::abs(disc->x-(2+1.f/6)*spacing)>.01f || std::abs(disc->y-(-1+1.f/6)*spacing)>.01f ||
       std::abs(disc->radius-std::sqrt(1.f/9/3.14159265f)*spacing)>.01f) return 63;
    std::vector<PlanarPoint> reversed(third.rbegin(),third.rend());
    const auto flipped=refrozenDisc(reversed,{2,-1},30.);
    if(!flipped || std::abs(flipped->radius-disc->radius)>.01f || std::abs(flipped->x-disc->x)>.01f) return 64;
    if(refrozenDisc({{0,0},{1,0}},{0,0},1.) || refrozenDisc(third,{0,0},NAN) ||
       refrozenDisc({{0,0},{1,0},{2,0}},{0,0},1.)) return 65;
    RefrozenMap young{{{0,0},{10.,0,0,1}},{{1,0},{40.,0,0,1}},{{2,0},{70.,0,0,1}}};
    const auto aged=pruneRefrozen(young,59.);
    if(aged.size()!=2) return 73;
    if(young.contains({0,0}) || !young.contains({1,0}) || young.contains({2,0})) return 66;
    // A hole near its tile's edge reaches the tile beside it; a coarse sheet
    // over it carries it too; of two the one that closed last wins.
    const Refrozen nearEdge{10.,150.f,0.f,80.f};
    if(!reaches({{0,0},1},nearEdge) || !reaches({{1,0},1},nearEdge) || reaches({{2,0},1},nearEdge) ||
       !reaches({{0,0},4},nearEdge)) return 67;
    RefrozenMap two{{{0,0},{10.,150.f,0.f,80.f}},{{1,0},{20.,330.f,0.f,80.f}}};
    const auto pick=youngIce(two,{{1,0},1},30.);
    if(pick.size()!=2 || pick[0].at!=20. || pick[1].at!=10. || !youngIce(two,{{1,0},1},70.).empty() ||
       !youngIce(two,{{9,9},1},30.).empty()) return 68;
    // A piece's own hole stays first though a hole next door closed after it.
    RefrozenMap later{{{0,0},{10.,150.f,0.f,80.f}},{{1,0},{20.,170.f,0.f,80.f}}};
    const auto own=youngIce(later,{{0,0},1},30.);
    if(own.size()!=2 || own[0].at!=10. || own[1].at!=20.) return 69;
    // A sheet over many young holes names the most a renderer reads.
    RefrozenMap many;
    for(int i=0;i<6;++i) many[{i,0}]=Refrozen{10.+i,float(i)*spacing,0.f,40.f};
    const auto six=youngIce(many,{{0,0},8},30.);
    if(six.size()!=6 || six[0].at!=15. || six[5].at!=10.) return 70;
    for(int i=0;i<20;++i) many[{i%8,i/8}]=Refrozen{10.+i,float(i%8)*spacing,float(i/8)*spacing,40.f};
    const auto capped=youngIce(many,{{0,0},8},40.);
    if(capped.size()!=maxNewIce || capped[0].at!=29.) return 72;
    // A refrozen hole broken open again loses its record; a closed one keeps it.
    DamageMap states;
    states[{1,0}].until=40.;
    states[{0,0}].until=10.;
    RefrozenMap broken=two;
    const auto letGo=dropReopened(broken,states,30.);
    if(letGo.size()!=1 || letGo[0].at!=20. || broken.contains({1,0}) || !broken.contains({0,0})) return 71;
    return 0;
}
