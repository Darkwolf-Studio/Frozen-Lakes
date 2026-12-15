#pragma once
#include "LakeModel.h"
#include <string_view>

namespace lake_shore {
    // Placed references are indexed by origin. Include cells just past the
    // shoreline, where the root of a long mill can stand on dry land.
    template<class Visit> void shoreCells(Lake::Tile t,Visit visit) {
        constexpr float extent=Lake::spacing*.5f+800.f;
        const float x=t.x*Lake::spacing, y=t.y*Lake::spacing;
        const auto cell=[](float p) { return int(std::floor(p/4096.f)); };
        for(int cy=cell(y-extent);cy<=cell(y+extent);++cy)
            for(int cx=cell(x-extent);cx<=cell(x+extent);++cx) visit(Lake::Tile{cx,cy});
    }

    // Only consider a live collision patch. A mapped tile can be clipped,
    // awaiting its 3D, open at the impact point or part of an outgoing sheet.
    template<class Sample> std::optional<float> surfaceAt(float x,float y,Sample sample) {
        if(!std::isfinite(x)||!std::isfinite(y)||std::abs(x)>6500000.f||std::abs(y)>6500000.f) return {};
        const Lake::Tile tile{Lake::axis(x),Lake::axis(y)};
        for(int s=1;s<=8;s*=2) {
            const Lake::Patch p{{Lake::floor_multiple(tile.x,s),Lake::floor_multiple(tile.y,s)},s};
            const auto result=sample(tile,p);
            if(result.found) return result.surface;
        }
        return {};
    }
    struct SampleResult { bool found{}; std::optional<float> surface; };

    inline bool gooseName(std::string_view s) {
        const auto lower=[](char c) {return c>='A' && c<='Z' ? char(c+32) : c;};
        for(size_t i=0;i+5<=s.size();++i) {
            if(lower(s[i])!='g'||lower(s[i+3])!='s'||lower(s[i+4])!='e') continue;
            const auto c=lower(s[i+1]);
            if((c=='o'||c=='e') && lower(s[i+2])==c) return true;
        }
        return false;
    }
    // A swimming actor can retain its swim height if ice appeared on load.
    // Place the feet just above collision once and let Havok settle the bird.
    // Never drag a flying bird, a bird under deep ice, or a walker onto it.
    inline std::optional<float> footing(bool swimming,bool walkingRace,float z,std::optional<float> ice) {
        if(!swimming || !walkingRace || !ice || !std::isfinite(*ice) || !std::isfinite(z))return {};
        if(z<*ice-96.f || z>*ice+1.f)return {};
        return *ice+3.f;
    }
    template<class Sample> std::optional<float> gooseFooting(float x,float y,Sample surface) {
        const auto center=surface(x,y);
        if(!center) return {};
        for(auto [dx,dy]:std::array<Lake::PlanarPoint,4>{{{14,0},{-14,0},{0,14},{0,-14}}}) {
            const auto support=surface(x+dx,y+dy);
            if(!support || std::abs(*support-*center)>2.f) return {};
        }
        return center;
    }
}

