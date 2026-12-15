#include "LakeMills.h"
#include <RE/Skyrim.h>
#include <spdlog/spdlog.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <unordered_map>

namespace lake_mills {
namespace {
enum class Model { none, farm, solitude, mist };

Model identify(RE::TESBoundObject* base) {
    if (!base) return Model::none;
    switch (base->GetFormID()) {
    case 0xF3E42: case 0xF3E43: return Model::farm;
    case 0xB3FC0: return Model::solitude;
    case 0xB09EE: return Model::mist;
    }
    const char* path=nullptr;
    if (auto* moving=base->As<RE::BGSMovableStatic>()) path=moving->GetModel();
    else if (auto* fixed=base->As<RE::TESObjectSTAT>()) path=fixed->GetModel();
    if (!path) return Model::none;
    const char* leaf=std::strrchr(path,'\\');
    if (!leaf) leaf=std::strrchr(path,'/');
    leaf=leaf ? leaf+1 : path;
    if (!_stricmp(leaf,"Lumbermill01WaterWheel01.nif") ||
        !_stricmp(leaf,"Lumbermill01WaterWheel02.nif")) return Model::farm;
    if (!_stricmp(leaf,"SSawWaterWheel.nif")) return Model::solitude;
    if (!_stricmp(leaf,"FXMistMillWheel01.nif")) return Model::mist;
    return Model::none;
}

// Object identities are compared only. Every write uses a freshly resolved
// node from the attached cell, never a pointer retained from a previous 3D.
struct Spray {
    const RE::NiAVObject* hidden{};
    void set(RE::NiAVObject* node, bool ice) {
        if (node!=hidden) hidden=nullptr;
        if (!node) return;
        if (ice && !node->GetAppCulled()) {
            node->SetAppCulled(true);
            hidden=node;
        } else if (!ice && hidden) {
            node->SetAppCulled(false);
            hidden=nullptr;
        }
    }
};

struct Mill {
    RE::FormID base{};
    Model model{};
    Axle axle{};
    bool reported{};
    const float* paused{};
    float speed{};
    std::array<Spray,2> spray{};

    void turn(RE::FormID id, float* frequency, bool ice) {
        if (paused!=frequency) paused=nullptr;
        if (!frequency) return;
        if (ice && std::isfinite(*frequency) && *frequency!=0.f) {
            speed=*frequency;
            *frequency=0.f;
            paused=frequency;
            spdlog::info("Waterwheel {:08X} frozen at ({:.1f}, {:.1f}, {:.1f}), speed {}",
                id,axle.x,axle.y,axle.z,speed);
        } else if (!ice && paused) {
            if (*frequency==0.f) {
                *frequency=speed;
                spdlog::info("Waterwheel {:08X} resumed at speed {}",id,speed);
            }
            paused=nullptr;
        }
    }
};

std::unordered_map<RE::FormID,Mill> mills;

RE::NiAVObject* find(RE::NiAVObject* root, const char* name) {
    return root->GetObjectByName(RE::BSFixedString(name));
}

float* farmSpeed(RE::NiAVObject* parent) {
    // The wheel itself has no controller. Its parent owns the single Idle
    // sequence driving the rotor and the two spray emitters.
    for (auto* ctl=parent->GetControllers();ctl;ctl=ctl->GetNext()) {
        if (auto* mgr=ctl->AsNiControllerManager()) {
            if (auto* seq=mgr->GetSequenceByName("Idle")) return &seq->frequency;
        }
    }
    return nullptr;
}

void wheel(Mill& mill, RE::FormID id, RE::NiAVObject* root, Surface surface) {
    const bool solitude=mill.model==Model::solitude;
    auto* pivot=find(root,solitude ? "SSawWaterWheelMesh" : "SawWaterWheel03");
    const bool reverse=!solitude && !pivot;
    if (reverse) pivot=find(root,"SawWaterWheel02");
    if (!pivot || !pivot->parent) {
        mill.axle={};
        mill.paused=nullptr;
        return;
    }
    const auto& p=pivot->world.translate;
    const auto& frame=pivot->parent->world;
    // Solitude has the same paddles on a mirrored local Y shaft.
    const auto axis=frame.rotate*(solitude ? RE::NiPoint3{0,-1,0} : RE::NiPoint3{1,0,0});
    mill.axle={p.x,p.y,p.z,axis.x,axis.y,pivot->world.scale};
    const bool ice=surface && intersects(mill.axle,surface);
    float* frequency=nullptr;
    if (solitude) {
        for (auto* ctl=pivot->GetControllers();ctl;ctl=ctl->GetNext()) {
            if (ctl->IsTransformController()) { frequency=&ctl->frequency; break; }
        }
    } else frequency=farmSpeed(pivot->parent);
    if(surface && !mill.reported && frequency) {
        mill.reported=true;
        spdlog::info("Waterwheel {:08X} at {:.1f},{:.1f},{:.1f} axis {:.3f},{:.3f} scale {:.3f} initial ice {:.1f}",
            id,p.x,p.y,p.z,axis.x,axis.y,mill.axle.scale,surface(p.x,p.y).value_or(-1.f));
    }
    mill.turn(id,frequency,ice);
    mill.spray[0].set(find(root,solitude ? "PArray01" : reverse ? "PArray05" : "PArray07"),ice);
    mill.spray[1].set(find(root,solitude ? "PArray02" : reverse ? "PArray06" : "PArray08"),ice);
}

bool mistFrozen(const RE::NiPoint3& p) {
    // Mist is a separate placed effect. Only hide the one at a stopped wheel.
    float nearest=1.f;
    bool frozen=false;
    for (const auto& [id,mill]:mills) {
        const auto& a=mill.axle;
        if (mill.model==Model::mist || !(a.scale>0.f)) continue;
        const float dx=p.x-a.x,dy=p.y-a.y,dz=p.z-a.z;
        const float range=320.f*a.scale;
        const float d=(dx*dx+dy*dy+dz*dz)/(range*range);
        if (d<nearest) {
            nearest=d;
            frozen=mill.paused!=nullptr;
        }
    }
    return frozen;
}

bool apply(RE::FormID id, Mill& mill, RE::TESWorldSpace* world, Surface surface) {
    // Placed statics may have no live object handle after streaming.
    auto* ref=RE::TESForm::LookupByID<RE::TESObjectREFR>(id);
    if (!ref || ref->IsDeleted() || !ref->GetBaseObject() ||
        ref->GetBaseObject()->GetFormID()!=mill.base) return false;
    auto* cell=ref->GetParentCell();
    if (!cell || !cell->IsAttached()) return false;
    const bool active=surface && world && cell->GetRuntimeData().worldSpace==world;
    auto* root=ref->IsDisabled() ? nullptr : ref->Get3D();
    if (!root) {
        mill.axle={};
        return active;
    }
    if (mill.model==Model::mist) {
        mill.spray[0].set(find(root,"smoke05"),active && mistFrozen(ref->GetPosition()));
    } else wheel(mill,id,root,active ? surface : nullptr);
    return active;
}
}

void observe(RE::TESObjectREFR* ref) {
    if (!ref) return;
    const auto model=identify(ref->GetBaseObject());
    if (model==Model::none) return;
    auto& mill=mills[ref->GetFormID()];
    const auto base=ref->GetBaseObject()->GetFormID();
    if (mill.base!=base) mill=Mill{};
    mill.base=base;
    mill.model=model;
}

void update(RE::TESWorldSpace* world, Surface surface) {
    // TES can populate static references after the first attached-cell
    // scan. Check for late arrivals in the two vanilla lake towns too.
    if(world && surface && world->GetFormID()==0x3C) {
        for(RE::FormID id : {0xA1FF4u,0x10FB60u,0xA1FF2u,0x10FB62u}) {
            if(mills.contains(id))continue;
            auto* ref=RE::TESForm::LookupByID<RE::TESObjectREFR>(id);
            if(ref && ref->GetParentCell() && ref->GetParentCell()->IsAttached())
                observe(ref);
        }
    }
    // Resolve rotors first so nearby mist uses the same frame's ice state.
    for (bool mist : {false,true}) {
        for (auto it=mills.begin();it!=mills.end();) {
            auto& [id,mill]=*it;
            if ((mill.model==Model::mist)==mist && !apply(id,mill,world,surface)) it=mills.erase(it);
            else ++it;
        }
    }
}

void reset() {
    update(nullptr,nullptr);
}
}
