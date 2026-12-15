#pragma once
#include "LakeModel.h"

namespace lake_shock {
// A detonated rune can strike only the first surface below its origin inside
// its real blast radius. A short offset picks up runes placed flush on ice.
template<class Point,class Pick> auto runeSurface(Point origin,float radius,Pick pick)->decltype(pick(origin,origin)) {
    if(!std::isfinite(origin.x) || !std::isfinite(origin.y) || !std::isfinite(origin.z) ||
       !std::isfinite(radius) || radius<=0.f) return {};
    Point start=origin, end=origin;
    start.z+=std::min(3.f,radius);
    end.z-=radius;
    return pick(start,end);
}
inline bool endpointMatches(float distance,float hitFraction) {
    return std::isfinite(distance) && distance>=3.f && hitFraction>=0 && hitFraction<=1 &&
           std::abs((distance+3.f)*hitFraction-distance)<=6.f;
}
// Physics can report every sample from a sustained beam, or the same contact
// from two paths. Bound main-thread work while a sweeping beam enters new ice.
class Contacts {
    struct Entry { std::uint32_t world{},epoch{}; Lake::Tile tile{}; double at{}; };
    std::array<Entry,32> entries{};
    std::size_t next{};
public:
    bool admit(std::uint32_t world,std::uint32_t epoch,Lake::Tile tile,double seconds) {
        if(!world || !std::isfinite(seconds)) return false;
        for(auto& e:entries) if(e.world==world && e.epoch==epoch && e.tile==tile) {
            if(seconds-e.at<.45) return false;
            e.at=seconds;
            return true;
        }
        entries[next]={world,epoch,tile,seconds};
        next=(next+1)%entries.size();
        return true;
    }
};
}
