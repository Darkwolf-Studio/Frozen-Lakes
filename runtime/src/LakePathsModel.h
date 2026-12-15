#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <optional>
#include <vector>

// Walking paths over frozen water, the part that needs no game: which navmesh
// triangles become walkable ice and where their corners go. The bed of a lake
// is navmesh like any other ground, but its triangles carry the Water flag and
// lie on the bottom, so a walker's path search never uses them. A copy of the
// navmesh with those triangles raised to the ice top and the flag cleared lets
// actors walk across; the triangle count, order and links stay the same, so
// every neighbouring navmesh still links to the same triangle indices.
namespace lake_paths {
// The Water triangle flag of a navmesh triangle (NVNM data).
inline constexpr std::uint16_t waterFlag=0x200;
inline constexpr std::uint16_t deletedFlag=0x8;
// How far under the ice top a dry corner still counts as the bank. Frozen
// Lakes puts the ice top 12 units over the water (Lake::freeboard); the
// navmesh's shore corners sit at or just under the water line.
inline constexpr float bankReach=32.f;
// How far apart the points a triangle is judged by may lie: a quarter of
// Frozen Lakes' 320-unit ice tile, so an opening that wide where the points
// are taken is always seen. Never more than maxSteps along an edge: a navmesh
// triangle is a few hundred units, and the cap only bounds the cost of a
// broken one.
inline constexpr float sampleStep=80.f;
inline constexpr int maxSteps=32;
// Where the points are taken: over the whole triangle bar a thin margin at
// its edges (a hole beside it shares its edge), or over its inner half only
// for a triangle that meets the bank, whose outer part reaches the bank line
// the ice stops at.
inline constexpr float wholeSpread=.9f;
inline constexpr float bankSpread=.5f;
// How far the ice tops under one triangle may differ and it still stands on
// one sheet: Frozen Lakes' 12-unit freeboard, the step its ice already makes
// over its own water. Where two sheets differ more (a seam between waters of
// different heights) the triangle is left as it is.
inline constexpr float seamReach=12.f;

struct Corner { float x{},y{},z{}; };
struct Triangle { std::array<std::uint16_t,3> corners{}; std::uint16_t flags{}; };

struct Plan {
    bool valid{};
    std::vector<std::uint8_t> lifted;   // one per triangle: raised onto the ice
    std::vector<std::uint8_t> flooded;  // one per triangle: a dry one whose corners rose over open water, made Water
    std::vector<float> height;          // one per corner: the corner's new height
    std::size_t count{};                // lifted triangles
};

// The ice top a triangle stands on, or nothing when it does not all stand on
// bearing ice: its middle and a grid of points spread round it (each point
// `spread` of the way from the middle to a point of the triangle) must all
// have ice no further than seamReach from the middle's, so a hole inside the
// triangle keeps it off the paths and so does a seam between two sheets.
template<class Surface>
std::optional<float> bearing(const Corner& a,const Corner& b,const Corner& c,Surface& surface,float spread) {
    const float mx=(a.x+b.x+c.x)/3.f, my=(a.y+b.y+c.y)/3.f;
    const std::optional<float> middle=surface(mx,my);
    if(!middle || !std::isfinite(*middle)) return {};
    const auto length=[](const Corner& p,const Corner& q){ return std::hypot(p.x-q.x,p.y-q.y); };
    const float inner=std::max({length(a,b),length(b,c),length(c,a)})*spread;
    const int steps=static_cast<int>(std::clamp(std::ceil(inner/sampleStep),1.f,static_cast<float>(maxSteps)));
    for(int i=0;i<=steps;++i)
        for(int j=0;i+j<=steps;++j) {
            const float u=static_cast<float>(i)/static_cast<float>(steps), v=static_cast<float>(j)/static_cast<float>(steps), w=1.f-u-v;
            const float x=mx+spread*(u*a.x+v*b.x+w*c.x-mx), y=my+spread*(u*a.y+v*b.y+w*c.y-my);
            const std::optional<float> here=surface(x,y);
            if(!here || !std::isfinite(*here) || std::abs(*here-*middle)>seamReach) return {};
        }
    return middle;
}

// surface(x,y) answers the top of ice that bears an actor at that point, or
// nothing where there is no ice, open water or a hole.
//   - A triangle is raised when it was Water in the original navmesh, is not
//     deleted, it stands on bearing ice (`bearing`: no hole inside it; for a
//     triangle with a corner at the bank only its inner half is asked), and
//     its middle is no higher than the ice top (water above a frozen basin is
//     a different water).
//   - A corner shared with a dry triangle at the shore (no lower than
//     bankReach under the ice top) never moves: the bank stays where it is and
//     the raised sheet slopes up to it, so no step is left at the shore. A dry
//     triangle deeper down (a rock or shelf on the bed with no Water flag) does
//     not hold its corners on the bottom: they go up with the sheet, and a
//     deep dry triangle that stands on bearing ice carries the raise on to its
//     other corners, so a rock made of several triangles rises whole.
//   - A corner below the ice goes up to the ice top; one already above it
//     stays (a corner never goes down).
//   - A dry triangle lying wholly under the ice level (no corner within
//     bankReach of the ice top) whose corners rose but that does not stand
//     on bearing ice (a shelf inside a hole) is flagged Water in the copy, so
//     walkers keep off it, and given back its own flags when the raise is
//     taken back. A bank triangle, with a corner up at the shore, never is.
template<class Surface>
Plan plan(const std::vector<Triangle>& triangles,const std::vector<Corner>& corners,Surface surface) {
    Plan out;
    out.lifted.assign(triangles.size(),0);
    out.flooded.assign(triangles.size(),0);
    out.height.resize(corners.size());
    for(std::size_t i=0;i<corners.size();++i) {
        if(!std::isfinite(corners[i].x) || !std::isfinite(corners[i].y) || !std::isfinite(corners[i].z)) return {};
        out.height[i]=corners[i].z;
    }
    std::vector<std::uint8_t> dry(corners.size(),0);
    std::vector<float> top(corners.size(),-std::numeric_limits<float>::infinity());
    for(const auto& t:triangles) {
        for(auto c:t.corners) if(c>=corners.size()) return {};
        if(!(t.flags & waterFlag) && !(t.flags & deletedFlag))
            for(auto c:t.corners) dry[c]=1;
    }
    for(std::size_t i=0;i<triangles.size();++i) {
        const auto& t=triangles[i];
        if(!(t.flags & waterFlag) || (t.flags & deletedFlag)) continue;
        const auto& a=corners[t.corners[0]];
        const auto& b=corners[t.corners[1]];
        const auto& c=corners[t.corners[2]];
        const std::optional<float> middle=surface((a.x+b.x+c.x)/3.f,(a.y+b.y+c.y)/3.f);
        if(!middle || !std::isfinite(*middle)) continue;
        const bool bank=std::ranges::any_of(t.corners,[&](auto k){ return dry[k] && corners[k].z>=*middle-bankReach; });
        const std::optional<float> ice=bearing(a,b,c,surface,bank ? bankSpread : wholeSpread);
        if(!ice || (a.z+b.z+c.z)/3.f>*ice) continue;
        out.lifted[i]=1;
        ++out.count;
        for(auto k:t.corners) top[k]=std::max(top[k],*ice);
    }
    // A dry triangle touched by the raise, asked of the ice once.
    std::vector<std::uint8_t> asked(triangles.size(),0);
    std::vector<std::optional<float>> stands(triangles.size());
    const auto standsOn=[&](std::size_t i) -> const std::optional<float>& {
        if(!asked[i]) {
            const auto& t=triangles[i];
            stands[i]=bearing(corners[t.corners[0]],corners[t.corners[1]],corners[t.corners[2]],surface,wholeSpread);
            asked[i]=1;
        }
        return stands[i];
    };
    // The level a dry triangle is measured against (the highest ice top over
    // its corners), and whether it lies wholly under it: no corner within
    // bankReach of that level, so it is no bank.
    const auto deep=[&](const Triangle& t,float& level) {
        level=-std::numeric_limits<float>::infinity();
        for(auto c:t.corners) level=std::max(level,top[c]);
        return std::isfinite(level) && std::ranges::none_of(t.corners,[&](auto c){ return corners[c].z>=level-bankReach; });
    };
    // A deep dry triangle on bearing ice passes the raise on to its corners.
    // Each pass only lifts a corner's top to an ice top already found, so
    // this ends once no corner takes a higher one.
    for(bool grew=true;grew;) {
        grew=false;
        for(std::size_t i=0;i<triangles.size();++i) {
            const auto& t=triangles[i];
            if((t.flags & waterFlag) || (t.flags & deletedFlag)) continue;
            float level{};
            if(!deep(t,level) || !standsOn(i)) continue;
            for(auto c:t.corners)
                if(top[c]<level) { top[c]=level; grew=true; }
        }
    }
    for(std::size_t i=0;i<corners.size();++i)
        if(std::isfinite(top[i]) && !(dry[i] && corners[i].z>=top[i]-bankReach))
            out.height[i]=std::max(corners[i].z,top[i]);
    for(std::size_t i=0;i<triangles.size();++i) {
        const auto& t=triangles[i];
        if((t.flags & waterFlag) || (t.flags & deletedFlag)) continue;
        if(std::ranges::none_of(t.corners,[&](auto c){ return out.height[c]!=corners[c].z; })) continue;
        float level{};
        if(!deep(t,level)) continue;
        if(!standsOn(i)) out.flooded[i]=1;
    }
    out.valid=true;
    return out;
}

// The corners the plan moves, with their new heights: every corner whose
// planned height is not where the original has it (a corner of a raised
// Water triangle, or one a deep dry triangle carried up with the sheet).
inline std::vector<std::pair<std::uint16_t,float>> moved(const std::vector<Corner>& corners,const Plan& p) {
    std::vector<std::pair<std::uint16_t,float>> out;
    for(std::size_t i=0;i<corners.size() && i<p.height.size();++i)
        if(p.height[i]!=corners[i].z) out.emplace_back(static_cast<std::uint16_t>(i),p.height[i]);
    return out;
}

// The pieces an obstacle cut of the engine's added to a raised navmesh. A
// cut keeps the triangles it covers and adds the pieces after the old ones,
// each inside the triangle it was cut from, so a triangle past
// `triangleCount` (the count when the raise was recorded) whose middle lies
// inside a lifted triangle is a piece of it: Water again with its parent,
// and each of its corners past `cornerCount` back at its parent's bed height
// under it. Pieces of a dry triangle are left as they are.
inline void adopt(std::vector<Triangle>& triangles,std::vector<Corner>& corners,std::size_t triangleCount,std::size_t cornerCount,
                  const std::vector<std::uint16_t>& lifted) {
    const auto valid=[&](const Triangle& t){ return std::ranges::all_of(t.corners,[&](auto c){ return c<corners.size(); }); };
    for(std::size_t i=triangleCount;i<triangles.size();++i) {
        auto& piece=triangles[i];
        if(!valid(piece)) continue;
        const auto& a=corners[piece.corners[0]];
        const auto& b=corners[piece.corners[1]];
        const auto& c=corners[piece.corners[2]];
        const float x=(a.x+b.x+c.x)/3.f, y=(a.y+b.y+c.y)/3.f;
        for(auto parent:lifted) {
            if(parent>=triangleCount || parent>=triangles.size() || !valid(triangles[parent])) continue;
            const auto& p0=corners[triangles[parent].corners[0]];
            const auto& p1=corners[triangles[parent].corners[1]];
            const auto& p2=corners[triangles[parent].corners[2]];
            const float area=(p1.x-p0.x)*(p2.y-p0.y)-(p2.x-p0.x)*(p1.y-p0.y);
            if(!std::isfinite(area) || area==0.f) continue;
            // The weights of a point in the parent; all three in [0, 1] = inside it.
            const auto weights=[&](float px,float py) {
                const float w1=((px-p0.x)*(p2.y-p0.y)-(p2.x-p0.x)*(py-p0.y))/area;
                const float w2=((p1.x-p0.x)*(py-p0.y)-(px-p0.x)*(p1.y-p0.y))/area;
                return std::array<float,3>{1.f-w1-w2,w1,w2};
            };
            const auto w=weights(x,y);
            if(std::ranges::any_of(w,[](float v){ return v<0.f || v>1.f; })) continue;
            piece.flags|=waterFlag;
            for(auto k:piece.corners) {
                if(k<cornerCount) continue;
                const auto u=weights(corners[k].x,corners[k].y);
                corners[k].z=u[0]*p0.z+u[1]*p1.z+u[2]*p2.z;
            }
            break;
        }
    }
}

// The flags a triangle gets in the new copy: only the Water bit is ours. Every
// other bit (links, doors, obstacles the engine cut meanwhile) stays as the
// current navmesh has it. A Water triangle loses the bit while raised; a dry
// one carries it only while flooded.
inline std::uint16_t flagsFor(std::uint16_t current,bool originalWater,bool lifted,bool flooded=false) {
    if(!originalWater) return flooded ? std::uint16_t(current | waterFlag) : std::uint16_t(current & ~waterFlag);
    return lifted ? std::uint16_t(current & ~waterFlag) : std::uint16_t(current | waterFlag);
}

// Which cells may carry raised navmesh: the player's cell and its neighbours
// out to ring cells. A cell is put back before it can leave the loaded grid:
// with uGridsToLoad n, cells detach past n/2, so the ring is n/2-1 and a cell
// at ring+1 is put back while still attached. 0 = the player's cell only;
// -1 = none (a grid of one cell).
inline int ring(std::uint32_t gridsToLoad) {
    if(gridsToLoad<3) return -1;
    return static_cast<int>(gridsToLoad/2)-1;
}
inline bool inRing(int playerX,int playerY,int cellX,int cellY,int reach) {
    return reach>=0 && std::abs(cellX-playerX)<=reach && std::abs(cellY-playerY)<=reach;
}
}
