#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>

namespace lake_melee {
// SSE often leaves VF_FULLPREC clear even when position occupies sixteen bytes.
// Attribute offsets, unlike total vertex stride, describe the position field.
constexpr bool fullPosition(std::uint64_t descriptor) {
    auto width=unsigned(descriptor&15u)*4u;
    const auto flags=descriptor>>44;
    for(unsigned i=1;i<=8;++i) {
        if(!(flags&(1u<<i))) continue;
        const unsigned offset=unsigned(descriptor>>(4*i+2))&0x3cu;
        if(offset && offset<width) width=offset;
    }
    return (flags&(1u<<10)) || width>=12;
}
enum class Held { fist,oneHand,twoHand,bow,crossbow,staff,shield,other };
constexpr bool physical(Held item,bool bash) {
    return item==Held::fist || item==Held::oneHand || item==Held::twoHand ||
        (bash && (item==Held::bow || item==Held::crossbow || item==Held::staff || item==Held::shield));
}
struct Mount { bool slotLeft,gripLeft; };
constexpr bool nativeMatches(Held held,Held reported,bool sameForm,bool omitted,bool mainHandReport,
                             bool bash,bool reportedBash) {
    if(!physical(held,bash) || (reportedBash && !bash)) return false;
    if(held==Held::fist) return omitted || reported==Held::fist;
    if(sameForm) return true;
    // Vanilla may attribute a shield bash to the main-hand weapon or omit the
    // source. Require the active bash and engine bash flag for those cases.
    return bash && reportedBash && (omitted || (held==Held::shield && mainHandReport));
}
constexpr Mount mount(Held right,Held left,bool attackLeft,bool bash) {
    if(bash && left==Held::shield) return {true,true};
    if(right==Held::twoHand) return {false,false};
    // The bow is usually in the right equipment slot but held by the left
    // hand. The actual biped clone below resolves either crossbow mount.
    if(right==Held::bow || right==Held::crossbow) return {false,true};
    if(left==Held::bow || left==Held::crossbow) return {true,true};
    if(bash && attackLeft && (left==Held::staff || left==Held::oneHand)) return {true,true};
    if(bash && right!=Held::fist && right!=Held::other) return {false,false};
    if(bash && (left==Held::staff || left==Held::oneHand)) return {true,true};
    return {attackLeft,attackLeft};
}
inline float halfValue(std::uint16_t value) {
    const int exponent=(value>>10)&31, fraction=value&1023;
    if(exponent==31) return NAN;
    return std::ldexp(float(exponent ? 1024+fraction : fraction),exponent ? exponent-25 : -24)*
           ((value&32768)?-1.f:1.f);
}
struct SkinWeights {
    std::array<unsigned,4> bone{};
    std::array<float,4> weight{};
};
inline std::optional<SkinWeights> weights(const std::array<std::uint16_t,4>& packed,const std::uint8_t* indices,
    const std::uint16_t* palette,unsigned paletteSize,unsigned boneCount) {
    if(!palette) return {};
    SkinWeights result;
    float sum=0.f;
    for(unsigned i=0;i<4;i++) {
        const float w=halfValue(packed[i]);
        if(!std::isfinite(w) || w<0.f) return {};
        if(w==0.f) continue;
        if(indices[i]>=paletteSize || palette[indices[i]]>=boneCount) return {};
        result.bone[i]=palette[indices[i]]; result.weight[i]=w; sum+=w;
    }
    if(sum<.95f || sum>1.05f) return {};
    for(auto& weight:result.weight) weight/=sum;
    return result;
}
template<class Point,class Transform>
std::optional<Point> skinPoint(const SkinWeights& skin,Transform transform) {
    Point result{};
    for(unsigned i=0;i<skin.weight.size();++i) {
        if(skin.weight[i]==0.f) continue;
        const auto p=transform(skin.bone[i]);
        if(!p || !std::isfinite(p->x) || !std::isfinite(p->y) || !std::isfinite(p->z)) return {};
        result+=*p*skin.weight[i];
    }
    return result;
}
// The reticle starts at the eye, but a weapon's actual reach starts at the
// striking hand. Every point reachable by that hand is within this eye radius.
inline float reticleSearchDistance(float weaponReach,float eyeToHand) {
    if(!std::isfinite(eyeToHand) || eyeToHand<0.f || eyeToHand>256.f ||
       !std::isfinite(weaponReach) || weaponReach<=0.f) return 0.f;
    return weaponReach+eyeToHand;
}
inline bool withinWeaponReach(float handDistanceSquared,float weaponReach) {
    return std::isfinite(handDistanceSquared) && handDistanceSquared>=.01f &&
           handDistanceSquared<=weaponReach*weaponReach;
}
// A head may have crossed before the first active animation sample. A real
// blade/head must reach the surface before its grip-to-tip segment can be cast.
inline bool touchesPlane(float grip,float extremity,float surface) {
    return std::isfinite(grip) && std::isfinite(extremity) && std::isfinite(surface) &&
           grip>surface && extremity<=surface+1.f && extremity<grip;
}
template<class Point,class Pick>
void traceSegment(const Point& from,const Point& to,const Point& feet,Pick pick) {
    const auto delta=to-from;
    const auto length=delta.SqrLength();
    const auto distance=std::max(from.GetSquaredDistance(feet),to.GetSquaredDistance(feet));
    if(!std::isfinite(length) || !std::isfinite(distance) || length<.01f ||
       length>256.f*256.f || distance>512.f*512.f) return;
    pick(from,to,delta);
}
template<class Point,class Pick>
void tracePosedExtremity(const Point& grip,Point tip,float surface,const Point& feet,Pick pick) {
    if(!touchesPlane(grip.z,tip.z,surface)) return;
    tip.z=std::min(tip.z,surface-1.f);
    traceSegment(grip,tip,feet,pick);
}
// Fractions describe time within the same pair of animation poses, so samples
// of different path lengths can still be compared. A tied blocker wins.
template<class Hit> struct FirstContact {
    bool solid{};
    float time{2};
    std::optional<Hit> ice;
    void consider(float t,std::optional<Hit> point) {
        if(!std::isfinite(t) || t<0 || t>1 || t>time) return;
        if(t==time && !ice) return;
        solid=true; time=t; ice=point;
    }
};
struct Window {
    bool active{},spent{};
    bool contactPhase(bool attacking,bool followThrough,bool nativeHit) const {
        // A delayed engine notification may finish an existing swing. It must
        // never create a second attack after that swing has closed.
        return attacking || (active && (followThrough || nativeHit));
    }
    void set(bool contact,bool nextSwing) {
        if((contact && !active) || nextSwing || !contact) spent=false;
        active=contact;
    }
    bool accept(bool solid) {
        if(!active || spent || !solid) return false;
        spent=true; return true;
    }
};
}
