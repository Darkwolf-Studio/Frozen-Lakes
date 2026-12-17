#pragma once
#include "LakeEdges.h"
#include <charconv>
#include <sstream>

namespace lake_holes {
struct Rim {
    RE::TESObjectSTAT* base{};
    std::string path;
    std::vector<Lake::PlanarPoint> aperture;
    bool inside(Lake::Tile tile,float x,float y) const {
        return Lake::insideContour(aperture,x/Lake::spacing-tile.x,y/Lake::spacing-tile.y);
    }
};
inline std::unordered_map<int,Rim> shapes;
inline std::unordered_set<const RE::TESBoundObject*> bases;
// The widest clearance a hole opened under weight offers an actor's sole, in
// world units: an actor wider than this can never fall through. Weight opens
// only the plain rims (style 0, no merged neighbours), so only those count.
inline float widest=-std::numeric_limits<float>::infinity();
inline float widestOf() {
    const auto same=[](const std::vector<Lake::PlanarPoint>& a,const std::vector<Lake::PlanarPoint>& b) {
        return std::ranges::equal(a,b,[](const auto& p,const auto& q){ return p.x==q.x && p.y==q.y; });
    };
    float best=-std::numeric_limits<float>::infinity();
    std::vector<const std::vector<Lake::PlanarPoint>*> seen;
    for(const auto& [key,rim]:shapes) {
        const int mask=key%16, style=key/16/9%2;
        if(style!=0 || mask!=0) continue;
        // Bank rows repeat the open-water contours; each is bounded once.
        if(std::ranges::any_of(seen,[&](const auto* other){ return same(*other,rim.aperture); })) continue;
        seen.push_back(&rim.aperture);
        best=std::max(best,Lake::clearanceBound(rim.aperture));
    }
    return best;
}
inline int key(int edge,int style,int bin,int mask) { return (((edge+1)*2+style)*9+bin)*16+mask; }
inline size_t load(RE::TESDataHandler* data) {
    shapes.clear(); bases.clear();
    std::ifstream file("Data/SKSE/Plugins/FrozenLakeHoles.tsv");
    for(std::string line;std::getline(file,line);) {
        if(line.empty() || line[0]=='#') continue;
        std::istringstream in(line);
        int edge,style,bin,mask;
        unsigned local;
        Rim rim;
        std::string polygon;
        if(!(in>>edge>>style>>bin>>mask>>std::hex>>local>>rim.path>>polygon) || edge< -1 || edge>2047 ||
           style<0 || style>1 || bin<0 || bin>8 || mask<0 || mask>15 || local<0x800 || local>0xfff) continue;
        rim.base=data->LookupForm<RE::TESObjectSTAT>(local,"FrozenLakes.esp");
        if(!rim.base) continue;
        rim.path=lake_edges::meshPath(std::move(rim.path));
        rim.aperture=lake_edges::parseContour(polygon);
        if(rim.aperture.size()<3) continue;
        bases.insert(rim.base);
        shapes.emplace(key(edge,style,bin,mask),std::move(rim));
    }
    widest=widestOf();
    return shapes.size();
}
inline const Rim* get(int edge,int style,int bin,int mask) {
    auto it=shapes.find(key(edge,style,bin,mask));
    return it==shapes.end()?nullptr:&it->second;
}
struct MeltSite {
    std::uint8_t bin{};
    float clearance{-std::numeric_limits<float>::infinity()};
};
inline MeltSite siteAt(const lake_edges::Edge* bank,int style,Lake::Tile t,float x,float y) {
    const int edge=bank?bank->variant:-1;
    const Lake::PlanarPoint point{x/Lake::spacing-t.x,y/Lake::spacing-t.y};
    MeltSite best;
    for(int bin=0;bin<9;++bin) {
        const auto* rim=get(edge,style,bin,0);
        if(!rim || (bank && rim->base==bank->bases[0])) continue;
        const float clearance=Lake::contourClearance(rim->aperture,point);
        if(clearance>best.clearance) best={static_cast<std::uint8_t>(bin),clearance};
    }
    return best;
}
// Worked out once, when the rims are read.
inline float widestClearance() { return widest; }
inline MeltSite meltSite(const lake_edges::Edge* bank,Lake::Tile t,float x,float y) {
    return siteAt(bank,1,t,x,y);
}
inline std::uint8_t impactBin(const lake_edges::Edge* bank,int style,Lake::Tile t,float x,float y) {
    const int edge=bank?bank->variant:-1;
    const auto preferred=Lake::contactBin(t,x,y);
    const auto* rim=get(edge,style,preferred,0);
    auto usable=[&](const Rim* item) {return item && (!bank || item->base!=bank->bases[0]);};
    if(usable(rim) && rim->inside(t,x,y)) return preferred;
    int best=preferred;
    float distance=std::numeric_limits<float>::max();
    for(int bin=0;bin<9;++bin) {
        const auto* candidate=get(edge,style,bin,0);
        if(!usable(candidate)) continue;
        const float dx=x/Lake::spacing-t.x-(bin%3-1)/3.f;
        const float dy=y/Lake::spacing-t.y-(bin/3-1)/3.f;
        const float d=dx*dx+dy*dy+(candidate->inside(t,x,y)?0.f:4.f);
        if(d<distance) {best=bin;distance=d;}
    }
    return static_cast<std::uint8_t>(best);
}
inline const Rim* select(RE::FormID world,const Lake::Heights& heights,const Lake::DamageMap& damage,Lake::Tile tile,double when) {
    auto d=damage.find(tile);
    if(d==damage.end() || d->second.until<=when) return nullptr;
    const auto* edge=lake_edges::find(world,tile);
    int mask=0;
    if(!edge) {
        const auto water=heights.find(tile);
        constexpr Lake::Tile offsets[]={{-1,0},{1,0},{0,-1},{0,1}};
        for(int i=0;i<4;++i) {
            const Lake::Tile neighbor{tile.x+offsets[i].x,tile.y+offsets[i].y};
            const auto level=heights.find(neighbor);
            if(level!=heights.end() && water!=heights.end() && std::abs(level->second-water->second)<.5f &&
               Lake::open(damage,neighbor,when) && !lake_edges::find(world,neighbor)) mask|=1<<i;
        }
    }
    return get(edge?edge->variant:-1,d->second.style,d->second.bin,mask);
}
}
