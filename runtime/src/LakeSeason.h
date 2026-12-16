#pragma once
#include "LakeModel.h"

namespace lake_season {
enum class Climate { mild, cold, arctic };
struct Bounds {
    Lake::Tile lo{INT32_MAX, INT32_MAX}, hi{INT32_MIN, INT32_MIN};
    void include(Lake::Tile t) {
        lo={std::min(lo.x,t.x),std::min(lo.y,t.y)};
        hi={std::max(hi.x,t.x),std::max(hi.y,t.y)};
    }
    int distance(Lake::Tile t) const {
        return std::max({0,lo.x-t.x,t.x-hi.x,lo.y-t.y,t.y-hi.y});
    }
    bool overlaps(Lake::Patch p) const {
        return p.first.x<=hi.x && p.first.y<=hi.y &&
            p.first.x+p.size>lo.x && p.first.y+p.size>lo.y;
    }
};
// A rank interval retains the shape of both fronts on a mid-season reversal.
// Freezing repairs open shore before growing lakeward; thaw peels back the shore.
struct Front {
    double shore{}, center{};
    double amount() const { return center-shore; }
    void advance(double delta) {
        if(delta>=0) {
            const double repair=std::min(shore,delta);
            shore-=repair;
            center=std::min(1.,center+(delta-repair));
        } else {
            shore=std::min(center,shore-delta);
            if(shore>=center) shore=center=0;
        }
    }
    bool valid() const {
        return std::isfinite(shore) && std::isfinite(center) && shore>=0 && center<=1 && shore<=center;
    }
};
struct Mask {
    std::uint16_t shore{}, center{};
    bool contains(std::uint8_t rank) const { return shore<=rank && rank<center; }
    bool valid() const { return shore<=center && center<=256; }
    auto operator<=>(const Mask&) const = default;
};

// Vertices on this lattice are shared by all cells in a basin. Corner zero is
// half a tile southwest of its center; the other corners follow counterclockwise.
inline constexpr Lake::Tile corners[]={{0,0},{1,0},{1,1},{0,1}};
struct Cell {
    Lake::Tile tile;
    std::uint8_t rank;
    std::array<std::uint8_t,4> cornerRanks{};
    unsigned footprint(Mask front) const {
        unsigned bits=0;
        for(unsigned i=0;i<4;++i)
            if(front.contains(cornerRanks[i])) bits|=1u<<i;
        return bits;
    }
};
template<class Outlet>
void buildCornerRanks(std::vector<Cell>& cells,Outlet isOutlet) {
    struct Samples { unsigned sum{}, count{}; bool outlet{}; };
    std::unordered_map<Lake::Tile,Samples,Lake::TileHash> vertices;
    for(const auto& cell:cells) {
        const bool outlet=isOutlet(cell.tile);
        for(const auto offset:corners) {
            auto& v=vertices[{cell.tile.x+offset.x,cell.tile.y+offset.y}];
            v.sum+=cell.rank;
            ++v.count;
            v.outlet|=outlet;
        }
    }
    for(auto& cell:cells) {
        for(unsigned i=0;i<4;++i) {
            const auto& v=vertices.at({cell.tile.x+corners[i].x,cell.tile.y+corners[i].y});
            // The permanent river-mouth cutout is already authored for this
            // cell. Pin it to shore so no seasonal mesh bridges running water.
            cell.cornerRanks[i]=static_cast<std::uint8_t>(v.outlet ? 0 : (v.sum+v.count/2)/v.count);
        }
    }
}
inline unsigned frontKey(Lake::Tile t,unsigned footprint) {
    auto h=std::uint32_t(t.x)*0x9e3779b9u ^ std::uint32_t(t.y)*0x85ebca6bu;
    h^=h>>16; h*=0x7feb352du; h^=h>>15;
    return footprint | ((h&1u)<<4);
}
// A concave bank can leave a square of shallow water between two mapped
// sides. Copy the actual ranks at the shared vertices. Never grow an edge
// from another fill, across a channel, or past an authored outlet.
struct BankCorner {
    Cell cell{};
    unsigned shared{};
    unsigned footprint(Mask front) const { return shared & cell.footprint(front); }
};
using BankCorners=std::unordered_map<Lake::Tile,BankCorner,Lake::TileHash>;
template<class Blocked>
BankCorners bankCorners(const std::vector<Cell>& tiles,Blocked blocked) {
    struct Neighbors { BankCorner fill; unsigned axes{}; };
    std::unordered_map<Lake::Tile,Neighbors,Lake::TileHash> gaps;
    for(const auto& source:tiles) {
        for(unsigned i=0;i<4;++i) {
            const auto a=corners[i], b=corners[(i+1)%4];
            const Lake::Tile t{source.tile.x+a.x+b.x-1,source.tile.y+a.y+b.y-1};
            if(blocked(t)) continue;
            auto& g=gaps[t];
            g.axes|=1u<<(i%2);
            g.fill.cell.tile=t;
            for(const unsigned k:{i,(i+1)%4}) {
                const auto opposite=(2*i+3-k)%4;
                g.fill.cell.cornerRanks[opposite]=source.cornerRanks[k];
                g.fill.shared|=1u<<opposite;
            }
        }
    }
    BankCorners result;
    for(const auto& [t,g]:gaps) if(g.axes==3) result.emplace(t,g.fill);
    return result;
}
inline Mask mask(Front f) {
    return {static_cast<std::uint16_t>(std::lround(f.shore*256.)),
            static_cast<std::uint16_t>(std::lround(f.center*256.))};
}
struct Thermal {
    Front front{};
    double lastHour{-1};
};
inline double equilibrium(Climate climate,int season,double bias) {
    // Typical water on a new visit, including regionally different shoulder seasons.
    // Strong sustained winter cold freezes the entire lake; stable summer opens it.
    constexpr double targets[3][4]={{.08,0,.16,1},{.33,0,.48,1},{.68,0,.80,1}};
    const auto base=targets[static_cast<unsigned>(climate)][std::clamp(season,1,4)-1];
    const double severity=std::clamp(std::abs(bias),0.,1.);
    // A mild weather reading nudges the seasonal baseline. Sustained extreme
    // temperatures can eventually freeze a summer lake or thaw a winter one.
    return std::lerp(base,bias>0 ? 1. : 0.,severity*severity);
}
inline void advance(Thermal& t,Climate climate,std::size_t count,int season,double hour,double bias,
                    double freezeRate=1.0,double thawRate=1.0) {
    if(!std::isfinite(hour) || hour<0) return;
    if(!std::isfinite(bias)) bias=0;
    const auto target=equilibrium(climate,season,0);
    if(t.lastHour<0) {
        t.front=season==1 && target>0 ? Front{1-target,1} : Front{0,target};
        t.lastHour=hour;
        return;
    }
    if(hour<=t.lastHour) { t.lastHour=hour; return; }
    const double delta=hour-t.lastHour;
    // A nearby weather reading describes the present; never apply it retroactively
    // across a wait, an indoor stay or time spent on another lake.
    const double observed=delta<=3 ? delta : 0;
    const double inertia=36.+std::min(178.,1.9*std::sqrt(double(count)));
    auto evolve=[&](double hours,double towards) {
        const double diff=towards-t.front.amount();
        constexpr double freezeRates[]{.77,1.,1.30}, thawRates[]{1.28,1.,.76};
        const auto index=static_cast<unsigned>(climate);
        const double rate=diff>0 ? freezeRates[index]*freezeRate : thawRates[index]*thawRate;
        const double limit=hours*rate/inertia;
        t.front.advance(std::clamp(diff,-limit,limit));
    };
    evolve(delta-observed,target);
    evolve(observed,equilibrium(climate,season,bias));
    t.lastHour=hour;
}
template<class H>
inline Mask visitMask(std::optional<Mask> visible,Mask target,bool legacy,int distance,H hidden) {
    // Beyond all drawn chunks (300 tile radius plus 16-tile chunks) and staging.
    if(!visible) return legacy ? Mask{0,256} : target;
    if(*visible!=target && distance>360 && hidden()) return target;
    return *visible;
}
}
