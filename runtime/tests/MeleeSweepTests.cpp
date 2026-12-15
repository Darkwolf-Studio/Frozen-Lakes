#include "MeleeSweep.h"
#include <limits>
#include <array>
#include <iostream>
struct Point {
    float x{},y{},z{};
    Point operator-(Point p) const {return {x-p.x,y-p.y,z-p.z};}
    Point operator*(float n) const {return {x*n,y*n,z*n};}
    Point& operator+=(Point p) {x+=p.x;y+=p.y;z+=p.z;return *this;}
    float SqrLength() const {return x*x+y*y+z*z;}
    float GetSquaredDistance(Point p) const {return (*this-p).SqrLength();}
};
int main() {
    using namespace lake_melee;
    FirstContact<int> c;
    c.consider(.75f,9); c.consider(.15f,std::nullopt); c.consider(.7f,10);
    if(!c.solid || c.ice || c.time!=.15f) return 1;
    c.consider(.1f,3);
    if(c.ice!=3) return 2;
    c.consider(.1f,std::nullopt); c.consider(.1f,3);
    if(c.ice) return 3;
    FirstContact<int> missing;
    missing.consider(-1.f,1); missing.consider(1.01f,1);
    missing.consider(std::numeric_limits<float>::quiet_NaN(),2);
    if(missing.solid) return 4;
    Window w;
    if(w.accept(true)) return 5;
    w.set(true,false);
    if(w.accept(false) || !w.accept(true) || w.accept(true)) return 6;
    w.set(true,false);
    if(w.accept(true)) return 7;
    w.set(true,true);
    if(!w.accept(true)) return 8;
    w.set(false,false);
    if(w.accept(true)) return 9;
    // Model sample crosses the lake well to the right of the actor. Neither
    // looking downward nor standing at the origin supplies the hit location.
    auto physical=[](Point from,Point to,bool rock) {
        FirstContact<Point> hit;
        traceSegment(from,to,Point{},[&](Point start,Point,Point movement){
            if(movement.z>=0) return;
            const float iceTime=-start.z/movement.z;
            Point p{start.x+movement.x*iceTime,start.y+movement.y*iceTime,0};
            if(p.x>10 && p.x<60) hit.consider(iceTime,p); // A modeled opening outside this slab.
            if(rock) hit.consider((8.f-start.z)/movement.z,std::nullopt);
        });
        return hit.ice;
    };
    const auto point=physical({20,15,20},{40,5,-20},false);
    if(!point || point->x!=30 || point->y!=10) return 10;
    if(physical({20,15,20},{40,5,-20},true)) return 11;
    if(physical({0,0,20},{0,0,-20},false) || physical({30,0,20},{30,0,5},false)) return 12;
    if(physical({30,0,510},{30,0,-20},false) || physical({30,600,20},{30,600,-20},false)) return 13;
    if(physical({30,0,20},{30,0,std::numeric_limits<float>::quiet_NaN()},false)) return 14;
    constexpr auto stock=0x1b00000650407ULL; // Actual SSE iron 1P weapon layout, 28-byte stride.
    constexpr auto half=0x1b00000430205ULL;  // Same attributes, eight-byte position field.
    if(!fullPosition(stock) || fullPosition(half)) return 15;
    // A warhammer uses the primary attachment on both sides of a combo. Dual
    // wielding still chooses the actual hand, and a shield bash uses the shield.
    if(mount(Held::twoHand,Held::fist,true,false).slotLeft ||
       mount(Held::twoHand,Held::fist,false,false).gripLeft ||
       !mount(Held::oneHand,Held::oneHand,true,false).gripLeft ||
       !mount(Held::oneHand,Held::shield,false,true).slotLeft) return 16;
    // Points on the striking geometry read from Skyrim - Meshes1.bsa. Rotate
    // the head/edge down in a fixture pose where both sampled tips are already
    // below the slab when the attack window opens. The previous sweep missed all three.
    const std::array<Point,9> iron{{{1.014f,65.329f,-.085f},    // WarHammer:0
                                   {11.336f,-5.168f,0.f},       // WarAxe:0
                                   {0.f,64.138f,0.f},           // IronLongSword:0
                                   {0.f,23.680f,.004f},         // IronDagger:0
                                   {0.f,39.603f,.057f},         // IronMace:0
                                   {0.f,93.497f,0.f},           // IronClaymore:0
                                   {-15.030f,57.424f,0.f},      // BattleAxe:0
                                   {22.264f,0.f,-1.200f},       // IronShield:0
                                   {-1.410f,-86.817f,1.543f}}}; // 1stPersonStaff01:0
    for(std::size_t i=0;i<iron.size();++i) {
        const auto mesh=iron[i];
        const bool side=i==1 || i==7;
        const float length=std::abs(side ? mesh.x : mesh.y);
        const Point grip{32,18,length-2.f};
        const Point tip{grip.x+(side ? mesh.y : mesh.x),grip.y+mesh.z,grip.z-length};
        if(physical({tip.x,tip.y,tip.z-1.f},tip,false)) return 17;
        for(bool rock:{false,true}) {
            std::optional<Point> strike;
            tracePosedExtremity(grip,tip,0.f,Point{},[&](Point a,Point b,Point){strike=physical(a,b,rock);});
            if(bool(strike)==rock || (strike && (strike->z!=0.f || strike->x<=10.f))) return 18;
        }
        bool traced=false;
        tracePosedExtremity(grip,{tip.x,tip.y,2.f},0.f,Point{},[&](auto,auto,auto){traced=true;});
        if(traced) return 19;
    }
    Window sameSwing;
    sameSwing.set(sameSwing.contactPhase(true,false,false),false);
    if(!sameSwing.accept(true)) return 20; // The physical hammer head struck.
    sameSwing.set(sameSwing.contactPhase(false,true,true),false);
    if(sameSwing.accept(true)) return 21;  // A native hit on follow-through.
    sameSwing.set(sameSwing.contactPhase(false,false,false),false);
    if(sameSwing.contactPhase(false,false,true)) return 22; // Late duplicate in idle.
    sameSwing.set(sameSwing.contactPhase(true,false,true),false);
    if(!sameSwing.accept(true)) return 23;  // A genuinely new swing may strike.
    for(auto item:{Held::bow,Held::crossbow,Held::staff,Held::shield}) {
        if(lake_melee::physical(item,false) || !lake_melee::physical(item,true)) return 24;
    }
    if(lake_melee::physical(Held::other,true) || !lake_melee::physical(Held::fist,false)) return 25;
    const auto bow=mount(Held::bow,Held::fist,false,true);
    const auto crossbow=mount(Held::fist,Held::crossbow,false,true);
    if(bow.slotLeft || !bow.gripLeft || !crossbow.slotLeft || !crossbow.gripLeft) return 26;
    if(mount(Held::staff,Held::fist,true,true).slotLeft ||
       !mount(Held::fist,Held::staff,false,true).slotLeft ||
       !mount(Held::fist,Held::fist,true,false).gripLeft) return 27;
    if(!nativeMatches(Held::shield,Held::oneHand,false,false,true,true,true) ||
       nativeMatches(Held::shield,Held::oneHand,false,false,true,true,false) ||
       nativeMatches(Held::shield,Held::oneHand,false,false,false,true,true)) return 28;
    if(!nativeMatches(Held::fist,Held::fist,false,true,false,false,false) ||
       nativeMatches(Held::oneHand,Held::fist,false,true,false,false,false) ||
       nativeMatches(Held::bow,Held::bow,true,false,false,false,false)) return 29;
    // Actual steel Dawnguard crossbow vertex (-14.639,17.430,2.680) has
    // 3/4 and 1/4 influence; even standard bows cannot use a bind-pose ray.
    const std::array<std::uint16_t,4> balance{14848,13312,0,0};
    const std::array<std::uint8_t,4> local{2,1,0,0};
    const std::array<std::uint16_t,3> palette{3,0,4}; // reordered as on a custom model
    const auto skin=weights(balance,local.data(),palette.data(),3,5);
    if(!skin || skin->bone[0]!=4 || skin->bone[1]!=0 ||
       skin->weight[0]!=.75f || skin->weight[1]!=.25f) return 30;
    if(weights(balance,local.data(),palette.data(),2,5) ||
       weights(balance,local.data(),palette.data(),3,4) ||
       weights({0x7c00,0,0,0},local.data(),palette.data(),3,5)) return 31;
    const Point boltBow{-14.639f,17.430f,2.680f};
    const auto posed=skinPoint<Point>(*skin,[&](unsigned bone)->std::optional<Point>{
        return Point{boltBow.x,boltBow.y,boltBow.z+(bone==4 ? -8.f : 4.f)};
    });
    if(!posed || std::abs(posed->z+2.320f)>.001f || touchesPlane(45.f,boltBow.z,0.f) ||
       !touchesPlane(45.f,posed->z,0.f)) return 32;
    if(skinPoint<Point>(*skin,[&](unsigned b)->std::optional<Point>{
        return b==4 ? std::optional(boltBow) : std::nullopt;
    })) return 33;
    if(!mount(Held::oneHand,Held::staff,true,true).slotLeft ||
        mount(Held::oneHand,Held::staff,false,true).slotLeft) return 34;
    // At Lake Ilinalta the real iron dagger has 98.7 units of combat reach.
    // Its player's eye was 118 units above the lake while the hand descended.
    constexpr float dagger=98.7f, eyeToIce=119.3f;
    if(eyeToIce<=dagger || reticleSearchDistance(dagger,43.f)<eyeToIce) return 35;
    if(withinWeaponReach(107.f*107.f,dagger) || !withinWeaponReach(86.f*86.f,dagger)) return 36;
    if(reticleSearchDistance(dagger,std::numeric_limits<float>::infinity())!=0.f ||
       withinWeaponReach(std::numeric_limits<float>::quiet_NaN(),dagger)) return 37;
    std::cout<<"Seven melee weapon types, shield, staff, bow skinning, fists, dual hand selection, "
               "blocked hits and bash-only ranged contacts passed.\n";
    return 0;
}
