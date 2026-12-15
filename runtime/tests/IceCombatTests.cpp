#include "LakeModel.h"
#include "LakePressure.h"
#include "MeleeSweep.h"
#include "AmmoImpact.h"
#include "LakeShock.h"
#include <iostream>

using namespace Lake;
struct Contact { Tile tile; PlanarPoint point; };

int main() {
    const Tile boots{10,5};
    const Contact ice{{11,5},{3501.f,1644.f}};
    DamageMap damage;
    constexpr double hour=100.;
    const auto swing=[&](auto observed,bool power,float roll) {
        lake_melee::Window window;
        window.set(true,false);
        WeaponResult result=WeaponResult::ignored;
        // Two reports of the same swing must still create only one strike.
        for(int i=0;i<2;++i) {
            if(!window.accept(observed.solid) || !observed.ice) continue;
            const auto [tile,p]=*observed.ice;
            result=weaponStrike(damage,tile,power,hour,contactBin(tile,p.x,p.y),p,roll);
        }
        return result;
    };
    lake_melee::FirstContact<Contact> miss;
    if(swing(miss,true,0)!=WeaponResult::ignored || !damage.empty()) return 1;
    lake_melee::FirstContact<Contact> enemy;
    enemy.consider(.7f,ice);
    enemy.consider(.2f,std::nullopt);
    if(swing(enemy,true,0)!=WeaponResult::ignored || !damage.empty()) return 2;

    lake_melee::FirstContact<Contact> strikeIce;
    strikeIce.consider(.6f,ice);
    if(swing(strikeIce,false,0)!=WeaponResult::cracked || open(damage,ice.tile,hour)) return 3;
    if(swing(strikeIce,false,.8f)!=WeaponResult::cracked || damage.contains(boots)) return 4;
    if(swing(strikeIce,false,.1f)!=WeaponResult::opened || !open(damage,ice.tile,hour)) return 5;
    damage.clear();
    if(swing(strikeIce,true,.99f)!=WeaponResult::opened || damage.contains(boots)) return 6;

    // Identical distance and random draw, different equipment. No combat input.
    const auto cross=[&](float weight) {
        lake_pressure::Tracker tracker;
        auto result=lake_pressure::Result::none;
        for(int i=0;i<=16;++i) {
            result=tracker.step(float(64*i),0.,.25*i,weight,0.f,[]{return .03f;});
            if(result!=lake_pressure::Result::none) break;
        }
        return result;
    };
    if(cross(20)!=lake_pressure::Result::none || cross(100)!=lake_pressure::Result::walk) return 7;
    int sheet{},wall{};
    if(lake_ammo::target(&sheet,&wall) || lake_ammo::target<int>(nullptr,nullptr) ||
       lake_ammo::target<int>(&sheet,nullptr)!=&sheet || lake_ammo::target<int>(nullptr,&sheet)!=&sheet ||
       lake_ammo::target(&sheet,&sheet)!=&sheet) return 8;
    lake_ammo::Shots<int> shots;
    auto alive=[](int h){return h==11;};
    damage.clear();
    for(int shot:{11,11,12}) {
        if(!shots.accept(shot,shot,.01,alive)) continue;
        const auto [t,xy]=ice;
        const auto result=weaponStrike(damage,t,false,hour,contactBin(t,xy.x,xy.y),xy,.1f,1);
        if(shot==11 && (result!=WeaponResult::cracked || !crackMark(damage,t))) return 9;
        if(shot==12 && (result!=WeaponResult::opened || damage.at(t).style!=1)) return 10;
    }
    if(!open(damage,ice.tile,hour) || damage.contains(boots)) return 11;
    if(!shots.accept(13,13,20.,alive) || shots.accept(11,11,21.,alive) ||
       !shots.accept(12,12,22.,alive) || shots.accept(0,0,23.,alive)) return 12;
    struct Position {float x,y,z;};
    const auto detonate=[](Position origin,float radius,float iceHeight,bool covered) {
        return lake_shock::runeSurface(origin,radius,[=](Position start,Position end){
            return !covered && start.x==origin.x && end.y==origin.y &&
                   start.z>=iceHeight && end.z<=iceHeight;
        });
    };
    const Position rune{3501,1644,120};
    if(!detonate(rune,320.f,120.f,false) || !detonate(rune,320.f,80.f,false) ||
        detonate(rune,320.f,-201.f,false) || detonate(rune,320.f,120.f,true) ||
        detonate(rune,0.f,120.f,false) || detonate({0,0,NAN},320.f,120.f,false)) return 13;
    std::cout<<"Melee and ammo contacts, duplicate suppression, impact-local fractures and holes, and worn load passed.\n";
}
