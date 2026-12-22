#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// Walking paths over frozen water, the part that needs no game: which navmesh
// triangles become walkable ice and where their corners go. The bed of a lake
// is navmesh like any other ground, but its triangles carry the Water flag and
// lie on the bottom, so a walker's path search never uses them. A copy of the
// navmesh with those triangles raised to the ice top and the flag cleared lets
// actors walk across; the triangle count, order and links stay the same, so
// every neighbouring navmesh still links to the same triangle indices.
namespace lake_paths {
// A path request can outlive removal from the cell. A detached mesh
// must keep its identity until its retirement list is the sole owner.
inline constexpr bool mayForgetIdentity(std::uint32_t owners) { return owners==1; }
// Never defer taking an existing raise off an opening. During the initial
// stream there is no raised mesh to restore, and partial sheets are transient.
inline constexpr bool deferFirstRaise(bool hasRaised,bool moved,bool pending,bool settled) {
    return !hasRaised && moved && pending && !settled;
}

// The streaming queue is sorted from the player out. Distant sheets can
// still be loading when the whole nearby crossing has collision. Only use
// this as a scheduling hint. The plan still tests every triangle and hole.
template<class Queue,class Distance,class Supported>
bool localIceReady(const Queue& queue,Distance distance,Supported supported) {
    constexpr int nearTiles=6;  // 1,920 units, inside the fine ice footprint
    bool any=false;
    for(const auto& patch:queue) {
        if(distance(patch)>nearTiles) break;
        if(!supported(patch)) return false;
        any=true;
    }
    return any;
}

// The Water triangle flag of a navmesh triangle (NVNM data).
inline constexpr std::uint16_t waterFlag=0x200;
inline constexpr std::uint16_t deletedFlag=0x8;

// Water can stream in after the ice has settled, even in the first cell
// with no raised neighbours. Ignore unrelated replacements on dry land.
template<class Triangles,class Flags>
bool arrivedOverIce(bool inside, bool changed, const Triangles& triangles, Flags flags) {
    if(!inside || !changed) return false;
    for(const auto& t:triangles)
        if((flags(t)&(waterFlag|deletedFlag))==waterFlag) return true;
    return false;
}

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
// its edges (a hole beside it shares its edge).
inline constexpr float wholeSpread=.9f;
// How far off the shore (a bank corner, or an edge between two) the ice of a
// triangle that meets the bank may be missing: the ice stops a little short
// of the bank line. A wider strip of open water along the shore, as in a
// freeze-up or a thaw, keeps the triangle off the paths.
inline constexpr float shoreGap=64.f;
// How far the ice tops under one triangle may differ and it still stands on
// one sheet: Frozen Lakes' 12-unit freeboard, the step its ice already makes
// over its own water. Where two sheets differ more (a seam between waters of
// different heights) the triangle is left as it is.
inline constexpr float seamReach=12.f;
// How far apart the points an edge is judged by may lie. An edge is what a
// walker crosses, and an opening in the ice can lie wholly on one between the
// points taken inside the triangles on its two sides.
inline constexpr float edgeStep=40.f;
struct Corner { float x{},y{},z{}; };

// Require support at both feet and along the approach. Keep the ordinary
// behavior for someone still on dry land, even one step from the bank.
template<class Surface>
bool pursuitSpan(const Corner& from,const Corner& to,float distance,const Surface& surface) {
    if(!(distance>=480.f && distance<=3200.f)) return false;
    const auto top=surface(to.x,to.y);
    if(!top || !(std::abs(to.z-*top)<=16.f && std::abs(from.z-*top)<=bankReach)) return false;
    const int steps=static_cast<int>(std::ceil(distance/edgeStep));
    for(int i=1;i<=steps;++i) {
        const float t=float(i)/steps;
        const auto z=surface(to.x+t*(from.x-to.x),to.y+t*(from.y-to.y));
        if(!z || !(std::abs(*z-*top)<=seamReach)) return false;
    }
    return true;
}

// Give a distant melee strafe time to develop. Restart the clock whenever
// it gains ground or the actor leaves this action. Bound repeat requests so
// an unreachable target cannot make the AI restart its move every tick.
struct CircleProgress {
    std::uint64_t since{},last{},cooldown{};
    std::uint32_t action{};
    float initial{};
    bool reconsider(std::uint64_t now,float distance,std::uint32_t thread) {
        if(now<cooldown) return false;
        const bool fresh=!last || now-last>450 || action!=thread;
        action=thread;
        last=now;
        if(fresh || initial-distance>=80.f) {
            since=now;
            initial=distance;
            return false;
        }
        if(now-since<1250) return false;
        cooldown=now+2000;
        last=0;
        return true;
    }
};

// A stationary target can produce a sequence of short Advance requests that
// never get a route. Changing action threads does not change that target.
// Let one circle finish early per approach, then leave room for a flanking
// move. Only fail an Advance that is itself waiting on a repeated search.
struct PursuitProgress {
    CircleProgress circle;
    Corner target{};
    float gap{},retryStamp{};
    std::uint64_t observed{},since{},firstWait{},lastWait{},requestSince{},retryAfter{};
    unsigned failures{};
    bool circled{},repeated{};

    void observe(std::uint64_t now,Corner end,float distance) {
        if(!observed || now-observed>450 || std::hypot(target.x-end.x,target.y-end.y)>80.f ||
           std::abs(target.z-end.z)>16.f || gap-distance>=128.f) {
            *this={};
            target=end;
            gap=distance;
            since=now;
        }
        observed=now;
    }
    bool reconsiderCircle(std::uint64_t now,float distance,std::uint32_t thread) {
        if(circled || now<retryAfter || !circle.reconsider(now,distance,thread)) return false;
        circled=true;
        return true;
    }
    void moving() {
        firstWait=0;
        repeated=false;
    }
    bool waiting(std::uint64_t now,float stamp) {
        if(!observed || now-observed>360 || now<retryAfter || failures>=2 || !std::isfinite(stamp)) return false;
        if(!firstWait || now-lastWait>3500) {
            firstWait=requestSince=now;
            retryStamp=stamp;
            repeated=false;
        }
        // The game timer identifies a request. Counting AI ticks would
        // make a single slow search look like many failures at high FPS.
        if(stamp!=retryStamp) {
            retryStamp=stamp;
            requestSince=now;
            repeated=true;
        }
        lastWait=now;
        // Even a second request may deliver a usable path shortly after
        // the stamp changes. Let the new request run before taking action.
        if(!repeated || now-requestSince<500 || now-firstWait<1100 || now-since<2400) return false;
        ++failures;
        retryAfter=now+5000;
        firstWait=0;
        circled=true;
        return true;
    }
};
// How far the two sides of a link between navmeshes may end apart in height
// and a walker still crosses it: no more than a shore corner may stand off the
// ice top.
inline constexpr float linkReach=bankReach;
// How far apart sideways, and how little overlapping, two edges may be and
// still lie beside each other. Linked edges of Ilinalta's navmeshes lie on one
// line within 3 units.
inline constexpr float besideReach=8.f;

// A broad-phase test for all border edges of one loaded mesh. Heights
// deliberately stay out of this test. A neighbouring mesh may still need
// to rise to the same level, or be a bridge above the ice.
struct BorderBounds {
    float left=std::numeric_limits<float>::infinity(), bottom=left;
    float right=-left, top=right;
    void add(const std::array<Corner,2>& edge) {
        for(const auto& v:edge) {
            left=std::min(left,v.x); right=std::max(right,v.x);
            bottom=std::min(bottom,v.y); top=std::max(top,v.y);
        }
    }
    bool nearEdge(float x0,float y0,float x1,float y1) const {
        return right>=x0-besideReach && left<=x1+besideReach &&
               top>=y0-besideReach && bottom<=y1+besideReach;
    }
};
inline constexpr float besideOverlap=1.f;
// How far off its parent's plane a corner of a cut piece may lie.
inline constexpr float pieceReach=8.f;

struct Triangle { std::array<std::uint16_t,3> corners{}; std::uint16_t flags{}; };

struct Plan {
    bool valid{};
    std::vector<std::uint8_t> lifted;   // one per triangle: raised onto the ice
    std::vector<std::uint8_t> flooded;  // one per triangle: a dry one whose corners rose over open water, made Water
    std::vector<std::uint8_t> closed;   // one per triangle: raised, but left Water as a link of it ends at another height
    std::vector<float> height;          // one per corner: the corner's new height
    std::size_t count{};                // lifted triangles
    bool walks(std::size_t i) const { return lifted[i] && !closed[i]; }
};

// The ice top a triangle stands on, or nothing when it does not all stand on
// bearing ice: its middle and a grid of points spread round it (each point
// `spread` of the way from the middle to a point of the triangle) must all
// have ice no further than seamReach from the middle's, so a hole inside the
// triangle keeps it off the paths and so does a seam between two sheets.
// Points `skip` answers for are not asked.
template<class Surface,class Skip>
std::optional<float> bearing(const Corner& a,const Corner& b,const Corner& c,Surface& surface,float spread,Skip skip) {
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
            if(skip(x,y)) continue;
            const std::optional<float> here=surface(x,y);
            if(!here || !std::isfinite(*here) || std::abs(*here-*middle)>seamReach) return {};
        }
    return middle;
}

// Whether an opening's outline (a polygon, z unused) and a triangle share any
// point in plan: a corner of either inside the other, or two edges crossing.
inline bool overlaps(const Corner& a,const Corner& b,const Corner& c,const std::vector<Corner>& outline) {
    if(outline.size()<3) return false;
    const auto cross=[](const Corner& o,const Corner& p,const Corner& q){ return (p.x-o.x)*(q.y-o.y)-(p.y-o.y)*(q.x-o.x); };
    if(std::abs(cross(a,b,c))>0.f)
        for(const auto& p:outline) {
            const float d1=cross(a,b,p), d2=cross(b,c,p), d3=cross(c,a,p);
            if(!((d1<0.f || d2<0.f || d3<0.f) && (d1>0.f || d2>0.f || d3>0.f))) return true;
        }
    const auto inside=[&](const Corner& p) {
        bool in=false;
        auto q=outline.back();
        for(const auto& r:outline) {
            if((q.y>p.y)!=(r.y>p.y) && p.x<(r.x-q.x)*(p.y-q.y)/(r.y-q.y)+q.x) in=!in;
            q=r;
        }
        return in;
    };
    if(inside(a) || inside(b) || inside(c)) return true;
    const auto crosses=[&](const Corner& p1,const Corner& p2,const Corner& q1,const Corner& q2) {
        return ((cross(p1,p2,q1)>0.f)!=(cross(p1,p2,q2)>0.f)) && ((cross(q1,q2,p1)>0.f)!=(cross(q1,q2,p2)>0.f));
    };
    auto q=outline.back();
    for(const auto& r:outline) {
        if(crosses(a,b,q,r) || crosses(b,c,q,r) || crosses(c,a,q,r)) return true;
        q=r;
    }
    return false;
}

// Whether an opening in the ice lies anywhere in the triangle, edges and all:
// one that touches none of its edges is missed by `crossable`, and `bearing`
// leaves out the shore of a bank triangle. `outlines(minX,minY,maxX,maxY)`
// gives the outlines of the openings near a box, each tested exactly, so one
// small enough to lie between the points asked of `opening` is still seen.
template<class Opening,class Outlines>
bool openingIn(const Corner& a,const Corner& b,const Corner& c,Opening& opening,Outlines& outlines) {
    const auto length=[](const Corner& p,const Corner& q){ return std::hypot(p.x-q.x,p.y-q.y); };
    const float longest=std::max({length(a,b),length(b,c),length(c,a)});
    const int steps=static_cast<int>(std::clamp(std::ceil(longest/sampleStep),1.f,static_cast<float>(maxSteps)));
    for(int i=0;i<=steps;++i)
        for(int j=0;i+j<=steps;++j) {
            const float u=static_cast<float>(i)/static_cast<float>(steps), v=static_cast<float>(j)/static_cast<float>(steps), w=1.f-u-v;
            if(opening(u*a.x+v*b.x+w*c.x,u*a.y+v*b.y+w*c.y)) return true;
        }
    const auto [minX,maxX]=std::minmax({a.x,b.x,c.x});
    const auto [minY,maxY]=std::minmax({a.y,b.y,c.y});
    for(const auto& outline:outlines(minX,minY,maxX,maxY)) if(overlaps(a,b,c,outline)) return true;
    return false;
}

// No outlines: only the points asked of `opening` count.
inline std::vector<std::vector<Corner>> noOutlines(float,float,float,float) { return {}; }

// How far a point lies from the shore of a triangle: its corners at the bank
// and the edges between two of them.
inline float fromShore(const std::array<Corner,3>& corner,const std::array<bool,3>& bank,float x,float y) {
    float best=std::numeric_limits<float>::infinity();
    for(int k=0;k<3;++k) {
        if(!bank[k]) continue;
        const auto& p=corner[k];
        best=std::min(best,std::hypot(x-p.x,y-p.y));
        if(!bank[(k+1)%3]) continue;
        const auto& q=corner[(k+1)%3];
        const float dx=q.x-p.x, dy=q.y-p.y, span=dx*dx+dy*dy;
        if(span<=0.f) continue;
        const float t=std::clamp(((x-p.x)*dx+(y-p.y)*dy)/span,0.f,1.f);
        best=std::min(best,std::hypot(x-(p.x+t*dx),y-(p.y+t*dy)));
    }
    return best;
}

// Whether a walker can cross the triangle's edges: no opening in the ice on any
// of them, and bearing ice along them. The ice stops at the bank line, so the
// shoreGap of an edge nearest a bank corner need not bear, but an opening there
// still counts; an edge between two bank corners runs along the shore.
template<class Surface,class Opening>
bool crossable(const std::array<Corner,3>& corner,const std::array<bool,3>& bank,float ice,Surface& surface,Opening& opening) {
    for(int e=0;e<3;++e) {
        const auto& p=corner[e];
        const auto& q=corner[(e+1)%3];
        const bool from=bank[e], to=bank[(e+1)%3];
        const float length=std::hypot(q.x-p.x,q.y-p.y);
        const int steps=static_cast<int>(std::clamp(std::ceil(length/edgeStep),1.f,static_cast<float>(4*maxSteps)));
        for(int i=0;i<=steps;++i) {
            const float t=static_cast<float>(i)/static_cast<float>(steps);
            const float x=p.x+t*(q.x-p.x), y=p.y+t*(q.y-p.y);
            if(opening(x,y)) return false;
            if((from && to) || (from ? t*length<shoreGap : t<1.f-wholeSpread) || (to ? (1.f-t)*length<shoreGap : t>wholeSpread)) continue;
            const std::optional<float> here=surface(x,y);
            if(!here || !std::isfinite(*here) || std::abs(*here-ice)>seamReach) return false;
        }
    }
    return true;
}

// surface(x,y) answers the top of ice that bears an actor at that point, or
// nothing where there is no ice, open water or a hole. opening(x,y) answers
// whether a hole in the ice lies there, as against land or open water.
//   - A triangle is raised when it was Water in the original navmesh, is not
//     deleted, it stands on bearing ice (`bearing`: for a triangle with a
//     corner at the bank, all but the shoreGap along its shore is asked), no
//     opening lies anywhere in it (`openingIn`), its middle is no higher than
//     the ice top (water above a frozen basin is a different water), and its
//     edges can be crossed (`crossable`).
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
//     on bearing ice at that level (a shelf inside a hole, or one whose
//     corner a higher sheet across a seam raised) is flagged Water in the copy, so
//     walkers keep off it, and given back its own flags when the raise is
//     taken back. A bank triangle, with a corner up at the shore, never is.
template<class Surface,class Opening,class Outlines>
Plan plan(const std::vector<Triangle>& triangles,const std::vector<Corner>& corners,Surface surface,Opening opening,Outlines outlines) {
    Plan out;
    out.lifted.assign(triangles.size(),0);
    out.flooded.assign(triangles.size(),0);
    out.closed.assign(triangles.size(),0);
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
        std::array<bool,3> atBank{};
        for(int k=0;k<3;++k) atBank[k]=dry[t.corners[k]] && corners[t.corners[k]].z>=*middle-bankReach;
        const bool bank=atBank[0] || atBank[1] || atBank[2];
        const std::array<Corner,3> abc{a,b,c};
        const auto ashore=[&](float x,float y){ return bank && fromShore(abc,atBank,x,y)<shoreGap; };
        const std::optional<float> ice=bearing(a,b,c,surface,wholeSpread,ashore);
        if(!ice || (a.z+b.z+c.z)/3.f>*ice || openingIn(a,b,c,opening,outlines) || !crossable(abc,atBank,*ice,surface,opening)) continue;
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
            const auto& a=corners[t.corners[0]];
            const auto& b=corners[t.corners[1]];
            const auto& c=corners[t.corners[2]];
            if(!openingIn(a,b,c,opening,outlines)) stands[i]=bearing(a,b,c,surface,wholeSpread,[](float,float){ return false; });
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
    // Whether a dry triangle stands on the sheet whose top reached its corners:
    // one that bears it at another height (a corner shared with a sheet across
    // a seam) is no part of that sheet.
    const auto onLevel=[&](std::size_t i,float level) {
        const auto& ice=standsOn(i);
        return ice && std::abs(*ice-level)<=seamReach;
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
            if(!deep(t,level) || !onLevel(i,level)) continue;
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
        if(!onLevel(i,level)) out.flooded[i]=1;
    }
    out.valid=true;
    return out;
}

template<class Surface,class Opening>
Plan plan(const std::vector<Triangle>& triangles,const std::vector<Corner>& corners,Surface surface,Opening opening) {
    return plan(triangles,corners,surface,opening,noOutlines);
}

template<class Surface>
Plan plan(const std::vector<Triangle>& triangles,const std::vector<Corner>& corners,Surface surface) {
    return plan(triangles,corners,surface,[](float,float){ return false; });
}

// The largest step in height between two linked edges, a-b and c-d, where they
// lie beside each other: linked edges of two navmeshes need not be equally
// long. Nothing when they do not lie beside each other at all.
inline std::optional<float> stepBetween(const Corner& a,const Corner& b,const Corner& c,const Corner& d) {
    const float dx=b.x-a.x, dy=b.y-a.y, length=dx*dx+dy*dy;
    const float ex=d.x-c.x, ey=d.y-c.y, other=ex*ex+ey*ey;
    if(!(length>0.f) || !(other>0.f)) return {};
    const auto along=[&](const Corner& p){ return ((p.x-a.x)*dx+(p.y-a.y)*dy)/length; };
    const float s=along(c), t=along(d);
    const float from=std::max(0.f,std::min(s,t)), to=std::min(1.f,std::max(s,t));
    if(!((to-from)*std::sqrt(length)>besideOverlap)) return {};
    const auto aside=[&](const Corner& p){ return std::abs((p.x-a.x)*dy-(p.y-a.y)*dx)/std::sqrt(length); };
    if(std::max(aside(c),aside(d))>besideReach) return {};
    float step=0.f;
    for(const float at:{from,to}) {
        const float x=a.x+at*dx, y=a.y+at*dy;
        const float u=std::clamp(((x-c.x)*ex+(y-c.y)*ey)/other,0.f,1.f);
        step=std::max(step,std::abs(a.z+at*(b.z-a.z)-(c.z+u*(d.z-c.z))));
    }
    return step;
}

// Compare successive listings by form ID. A mesh that attaches or detaches
// changes the far side of a link just as a replacement of that mesh can.
template<class Seen,class Live,class Identify>
std::unordered_set<std::uint32_t> changedMeshes(std::unordered_map<std::uint32_t,Seen>& previous,
        const std::unordered_map<std::uint32_t,Live>& loaded,Identify identify) {
    std::unordered_set<std::uint32_t> changed;
    for(const auto& [id,mesh]:loaded) {
        const auto now=identify(mesh);
        const auto [last,added]=previous.try_emplace(id,now);
        if(!added && last->second==now) continue;
        last->second=now;
        changed.insert(id);
    }
    std::erase_if(previous,[&](const auto& item){
        if(loaded.contains(item.first)) return false;
        changed.insert(item.first);
        return true;
    });
    return changed;
}

// Keep the targets named by portals even while absent, and the owners of
// edges that met unlinked borders in the last plan. A replacement can remove
// the very edge that would otherwise tell us to revisit that plan.
struct LinkWatch {
    std::unordered_set<std::uint32_t> targets;
    std::vector<std::array<Corner,2>> unlinked;
    float minX{},minY{},maxX{},maxY{};
    void track(bool linked,std::uint32_t to,const std::array<Corner,2>& edge) {
        if(linked) { targets.insert(to); return; }
        if(unlinked.empty()) {
            minX=maxX=edge[0].x;
            minY=maxY=edge[0].y;
        }
        for(const auto& v:edge) {
            minX=std::min(minX,v.x); maxX=std::max(maxX,v.x);
            minY=std::min(minY,v.y); maxY=std::max(maxY,v.y);
        }
        unlinked.push_back(edge);
    }
    bool affected(const std::unordered_set<std::uint32_t>& changed) const {
        return std::ranges::any_of(targets,[&](auto id){ return changed.contains(id); });
    }
    // A new edge can also meet an unlinked border for the first time.
    bool meets(const std::array<Corner,2>& edge) const {
        // A newly attached cell can bring many edges far from this mesh.
        if(std::max(edge[0].x,edge[1].x)<minX-besideReach || std::min(edge[0].x,edge[1].x)>maxX+besideReach ||
           std::max(edge[0].y,edge[1].y)<minY-besideReach || std::min(edge[0].y,edge[1].y)>maxY+besideReach) return false;
        return std::ranges::any_of(unlinked,[&](const auto& side){
            return stepBetween(side[0],side[1],edge[0],edge[1]).has_value();
        });
    }
};

// An edge at the border of this navmesh, and every border edge of another that
// may lie beside it, as those navmeshes stand now. The game records one far
// triangle for a link and picks it anew at every swap, though a fifth of
// Ilinalta's linked edges lie beside two or three: judged by the recorded one,
// each swap gave another answer and so another swap.
struct Link {
    std::uint16_t triangle{};
    std::uint8_t edge{};   // from corner `edge` to the next
    bool linked{true};     // the game has a link here, to a navmesh that may not be loaded
    std::vector<std::array<Corner,2>> others;
};
// Keeps a link closed while its two sides end at different heights: the
// triangle this plan moved stays Water, or is made Water, until they agree
// with every far edge beside it. A link with none loaded stays closed too.
// Only the side that moved closes, which closes the link both ways; a step the
// navmeshes came with is not ours. The heights themselves never depend on a
// link, so two neighbours settle after each has seen the other once.
inline void closeLinks(const std::vector<Triangle>& triangles,const std::vector<Corner>& corners,Plan& p,const std::vector<Link>& links) {
    for(const auto& link:links) {
        if(link.triangle>=triangles.size() || link.edge>2) continue;
        const auto& t=triangles[link.triangle];
        if(t.flags & deletedFlag) continue;
        const auto i=t.corners[link.edge], j=t.corners[(link.edge+1)%3];
        if(!p.lifted[link.triangle] && p.height[i]==corners[i].z && p.height[j]==corners[j].z) continue;
        bool beside=false, apart=false;
        for(const auto& other:link.others)
            if(const auto step=stepBetween({corners[i].x,corners[i].y,p.height[i]},{corners[j].x,corners[j].y,p.height[j]},other[0],other[1])) {
                beside=true;
                apart|=!(*step<linkReach);
            }
        if(beside ? !apart : !link.linked) continue;
        if(p.lifted[link.triangle]) p.closed[link.triangle]=1;
        else if(!(t.flags & waterFlag)) p.flooded[link.triangle]=1;
    }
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

// The navmesh as its plugin made it, kept from before the first raise and never
// changed by what the engine cuts or undoes meanwhile.
struct Base { std::vector<Triangle> triangles; std::vector<Corner> corners; };

// Takes a raise back out of the navmesh as it stands now: every triangle and
// corner of the base gets its own Water bit and height again, however many
// there are now. An obstacle cut of the engine's keeps the triangles it covers,
// deleted, and adds pieces after the old ones; undoing it takes the pieces away
// again. A piece is found by its place, not its number: all three of its
// corners lie in its parent and on the parent's plane as that stands now, so a
// cut in a bridge over the ice is never taken for one in the ice below it. It
// gets its parent's Water bit, and its new corners the parent's bed heights.
// Answers whether the navmesh is the base alone, with no cut in it.
inline bool restore(std::vector<Triangle>& triangles,std::vector<Corner>& corners,const Base& base) {
    const std::vector<Corner> now=corners;
    // A corner is the base's own where a triangle with the base's number and
    // corners still uses it and it stands where the base has it. A base taken
    // while a cut was in it holds that cut's corners too, and a later cut can
    // give the same number and place to a corner on another floor.
    std::vector<std::uint8_t> kept(corners.size(),0);
    for(std::size_t i=0;i<triangles.size() && i<base.triangles.size();++i)
        if(triangles[i].corners==base.triangles[i].corners)
            for(const auto c:triangles[i].corners) if(c<kept.size()) kept[c]=1;
    std::vector<std::uint8_t> own(corners.size(),0);
    for(std::size_t i=0;i<corners.size() && i<base.corners.size();++i)
        if(kept[i] && corners[i].x==base.corners[i].x && corners[i].y==base.corners[i].y) { own[i]=1; corners[i].z=base.corners[i].z; }
    const auto valid=[&](const Triangle& t){ return std::ranges::all_of(t.corners,[&](auto c){ return c<corners.size(); }); };
    const auto ours=[&](std::size_t i) {
        return i<base.triangles.size() && i<triangles.size() && triangles[i].corners==base.triangles[i].corners && valid(triangles[i]) &&
               std::ranges::all_of(triangles[i].corners,[&](auto c){ return own[c]!=0; });
    };
    const auto water=[](Triangle& t,const Triangle& from){ t.flags=static_cast<std::uint16_t>((t.flags & ~waterFlag) | (from.flags & waterFlag)); };
    bool whole=corners.size()>=base.corners.size() && triangles.size()>=base.triangles.size();
    std::vector<std::uint16_t> parents;
    for(std::size_t i=0;i<triangles.size();++i)
        if(ours(i)) { water(triangles[i],base.triangles[i]); parents.push_back(static_cast<std::uint16_t>(i)); }
    for(std::size_t i=0;i<triangles.size();++i) {
        auto& piece=triangles[i];
        if(ours(i)) continue;
        whole=false;
        if(!valid(piece)) continue;
        // The weights of a point in a parent; all three in [0, 1] = inside it.
        const auto weights=[&](const Triangle& parent,const Corner& at) {
            const auto& p0=now[parent.corners[0]];
            const auto& p1=now[parent.corners[1]];
            const auto& p2=now[parent.corners[2]];
            const float area=(p1.x-p0.x)*(p2.y-p0.y)-(p2.x-p0.x)*(p1.y-p0.y);
            const float w1=((at.x-p0.x)*(p2.y-p0.y)-(p2.x-p0.x)*(at.y-p0.y))/area;
            const float w2=((p1.x-p0.x)*(at.y-p0.y)-(at.x-p0.x)*(p1.y-p0.y))/area;
            return std::array<float,3>{1.f-w1-w2,w1,w2};
        };
        // The deleted triangle the piece lies flattest on; a live one only
        // where no deleted one fits.
        std::optional<std::uint16_t> best;
        bool bestDeleted=false;
        float bestOff=0.f;
        for(const auto parent:parents) {
            const bool gone=(triangles[parent].flags & deletedFlag)!=0;
            if(bestDeleted && !gone) continue;
            float off=0.f;
            for(const auto c:piece.corners) {
                const auto w=weights(triangles[parent],now[c]);
                if(!std::ranges::all_of(w,[](float v){ return v>=-.01f && v<=1.01f; })) { off=std::numeric_limits<float>::infinity(); break; }
                const auto& k=triangles[parent].corners;
                off=std::max(off,std::abs(now[c].z-(w[0]*now[k[0]].z+w[1]*now[k[1]].z+w[2]*now[k[2]].z)));
            }
            if(!(off<=pieceReach) || (best && bestDeleted==gone && off>=bestOff)) continue;
            best=parent; bestDeleted=gone; bestOff=off;
        }
        if(!best) continue;
        water(piece,base.triangles[*best]);
        for(const auto c:piece.corners) {
            if(own[c]) continue;
            const auto w=weights(triangles[*best],now[c]);
            const auto& k=base.triangles[*best].corners;
            corners[c].z=w[0]*base.corners[k[0]].z+w[1]*base.corners[k[1]].z+w[2]*base.corners[k[2]].z;
        }
    }
    return whole;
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
