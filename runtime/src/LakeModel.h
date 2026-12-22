#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Lake
{
    constexpr float spacing = 320.0f;
    constexpr float freeboard = 12.f;
    constexpr int radius = 29;
    struct Tile {
        int x{}, y{};
        auto operator<=>(const Tile&) const = default;
    };

    struct TileHash {
        std::size_t operator()(Tile t) const noexcept {
            return static_cast<std::size_t>((std::uint64_t(std::uint32_t(t.x)) * 11400714819323198485ULL) ^ std::uint32_t(t.y));
        }
    };
    struct Patch {
        Tile first;
        int size{1};
        auto operator<=>(const Patch&) const = default;
    };
    struct PatchHash {
        std::size_t operator()(Patch p) const noexcept { return TileHash{}(p.first) ^ (std::size_t(p.size) * 6364136223846793005ULL); }
    };
    struct CrackPoint { std::uint8_t u{},v{}; };
    struct Damage {
        float stress{};
        double at{}, until{};
        std::uint8_t bin{4}, style{};
        std::optional<CrackPoint> crack;
    };
    struct Saved { std::uint32_t world; std::int32_t x,y; float stress; double at,until; };
    static_assert(sizeof(Saved)==32);
    struct SavedV2 { Saved base; std::uint8_t bin{4},style{},reserved[6]{}; };
    static_assert(sizeof(SavedV2)==40);
    // Version 2 already allocated six reserved bytes. Old saves have zeros
    // here and keep their centered visual. The optional UV never affects the
    // physical hole bin or a running fire/refreeze timer.
    inline void packDamage(SavedV2& row,const Damage& d) {
        row.base.stress=d.stress; row.base.at=d.at; row.base.until=d.until;
        row.bin=d.bin; row.style=d.style;
        std::fill_n(row.reserved,6,std::uint8_t{});
        if(d.crack) {
            row.reserved[0]=0xc3;
            row.reserved[1]=d.crack->u;
            row.reserved[2]=d.crack->v;
        }
    }
    inline Damage restoreDamage(const SavedV2& row) {
        Damage d{row.base.stress,row.base.at,row.base.until,row.bin,row.style};
        if(row.reserved[0]==0xc3) d.crack=CrackPoint{row.reserved[1],row.reserved[2]};
        return d;
    }
    inline std::uint8_t contactBin(Tile tile,float x,float y) {
        auto bin=[](float pos,int idx) {return std::clamp(int(std::floor((pos/spacing-idx+.5f)*3.f)),0,2);};
        return static_cast<std::uint8_t>(bin(x,tile.x)+3*bin(y,tile.y));
    }
    struct PlanarPoint {float x,y;};
    // A hole that has frozen over again: the game hour it closed and the
    // opening it closed over, as a disc in world units (the aperture's
    // centroid and the radius of a circle of the same area). A renderer can
    // draw the young ice there growing in from the rim. Held for two days.
    struct Refrozen { double at{}; float x{},y{},radius{}; };
    using RefrozenMap = std::unordered_map<Tile,Refrozen,TileHash>;
    constexpr double refrozenHours=48.0;
    inline std::optional<Refrozen> refrozenDisc(const std::vector<PlanarPoint>& aperture,Tile tile,double at) {
        if(aperture.size()<3 || !std::isfinite(at)) return {};
        double area=0,cx=0,cy=0;
        auto a=aperture.back();
        for(auto b:aperture) {
            const double cross=double(a.x)*b.y-double(b.x)*a.y;
            area+=cross; cx+=(double(a.x)+b.x)*cross; cy+=(double(a.y)+b.y)*cross;
            a=b;
        }
        area*=.5;
        if(!(std::abs(area)>1e-6)) return {};
        cx/=6.*area; cy/=6.*area;
        constexpr double pi=3.14159265358979323846;
        return Refrozen{at,float((tile.x+cx)*spacing),float((tile.y+cy)*spacing),
                        float(std::sqrt(std::abs(area)/pi)*spacing)};
    }
    // Lets go of the records two days old or more (or from a later hour than
    // now); returns them, so the pieces they reached are marked again.
    inline std::vector<Refrozen> pruneRefrozen(RefrozenMap& refrozen,double hour) {
        std::vector<Refrozen> gone;
        std::erase_if(refrozen,[&](const auto& row) {
            if(hour-row.second.at<refrozenHours && row.second.at<=hour) return false;
            gone.push_back(row.second);
            return true;
        });
        return gone;
    }
    // How far from its centre a renderer may draw a refrozen hole's young ice:
    // the ragged rim reaches 1.2 radii, its edge and the front's noise a little more.
    inline float newIceReach(const Refrozen& r) { return r.radius*1.2f+30.f; }
    // Whether a patch's square of ice comes within that reach of the hole.
    inline bool reaches(Patch p,const Refrozen& r) {
        const float lowX=(p.first.x-.5f)*spacing, highX=(p.first.x+p.size-.5f)*spacing;
        const float lowY=(p.first.y-.5f)*spacing, highY=(p.first.y+p.size-.5f)*spacing;
        const float dx=std::max({lowX-r.x,0.f,r.x-highX}), dy=std::max({lowY-r.y,0.f,r.y-highY});
        return dx*dx+dy*dy<=newIceReach(r)*newIceReach(r);
    }
    // The most holes one piece names for a renderer. A piece is marked when it
    // is placed and when a hole near it closes or opens again, not when a hole
    // ages out, so it names more than a renderer draws: the renderer takes the
    // first ones still young, and one that has aged out leaves its place to
    // the next.
    constexpr std::size_t maxNewIce=16;
    // The young ice a patch carries: the holes that closed under two days ago
    // and whose young ice reaches it, up to maxNewIce. The holes of its own
    // tiles come first, so a hole closing next door never takes a piece's own
    // young ice away; within each, the one that closed last first.
    inline std::vector<Refrozen> youngIce(const RefrozenMap& refrozen,Patch p,double hour) {
        std::vector<std::pair<bool,Refrozen>> found;
        for(const auto& [tile,r]:refrozen)
            if(r.at<=hour && hour-r.at<refrozenHours && reaches(p,r))
                found.emplace_back(tile.x>=p.first.x && tile.x<p.first.x+p.size && tile.y>=p.first.y && tile.y<p.first.y+p.size,r);
        std::ranges::sort(found,[](const auto& a,const auto& b) {
            if(a.first!=b.first) return a.first;
            if(a.second.at!=b.second.at) return a.second.at>b.second.at;
            return std::tie(a.second.x,a.second.y)<std::tie(b.second.x,b.second.y);
        });
        std::vector<Refrozen> out;
        for(const auto& [own,r]:found) {
            if(out.size()==maxNewIce) break;
            out.push_back(r);
        }
        return out;
    }
    inline bool insideContour(const std::vector<PlanarPoint>& polygon,float x,float y) {
        if(polygon.size()<3) return false;
        bool inside=false;
        auto a=polygon.back();
        for(auto b:polygon) {
            if((a.y>y)!=(b.y>y) && x<(b.x-a.x)*(y-a.y)/(b.y-a.y)+a.x) inside=!inside;
            a=b;
        }
        return inside;
    }
    inline float contourClearance(const std::vector<PlanarPoint>& polygon, PlanarPoint point) {
        if (polygon.size()<3) return -std::numeric_limits<float>::infinity();
        float nearest=std::numeric_limits<float>::infinity();
        auto a=polygon.back();
        for(auto b:polygon) {
            const float dx=b.x-a.x, dy=b.y-a.y, length2=dx*dx+dy*dy;
            const float u=length2>0 ? std::clamp(((point.x-a.x)*dx+(point.y-a.y)*dy)/length2,0.f,1.f) : 0.f;
            const float ex=point.x-a.x-u*dx, ey=point.y-a.y-u*dy;
            nearest=std::min(nearest,ex*ex+ey*ey);
            a=b;
        }
        return (insideContour(polygon,point.x,point.y)?1.f:-1.f)*std::sqrt(nearest)*spacing;
    }

    // No point of the tile, which apertures centre on, has more clearance than
    // this: the best of a grid over it, plus half a grid cell's diagonal, as
    // the clearance changes by no more than the distance moved.
    inline float clearanceBound(const std::vector<PlanarPoint>& aperture,int steps=32) {
        if(aperture.size()<3 || steps<1) return -std::numeric_limits<float>::infinity();
        float best=-std::numeric_limits<float>::infinity();
        for(int i=0;i<=steps;++i)
            for(int j=0;j<=steps;++j)
                best=std::max(best,contourClearance(aperture,{-.5f+float(i)/steps,-.5f+float(j)/steps}));
        return best+spacing*std::sqrt(.5f)/steps;
    }

    // The stock Flames projectile can touch several places on its way out.
    // A melt requires repeated contacts within the same spot, even across a tile seam.
    template<class Contact> struct FlameFootprint {
        std::array<Contact,4> samples{};
        unsigned count{};
        double last=-std::numeric_limits<double>::infinity();
        unsigned sample(const Contact& contact,double seconds) {
            if(seconds-last<.24) return 0;
            if(count) {
                const auto& a=samples.front().point;
                const auto& b=contact.point;
                const float dx=b.x-a.x, dy=b.y-a.y, dz=b.z-a.z;
                constexpr float radius=spacing*.25f;
                if(seconds-last>.8 || dx*dx+dy*dy+dz*dz>radius*radius) count=0;
            }
            samples[count++]=contact;
            last=seconds;
            const auto accepted=count;
            if(count==samples.size()) count=0;
            return accepted;
        }
    };
    inline bool valid(const Saved& r) {
        return std::isfinite(r.stress) && std::isfinite(r.at) && std::isfinite(r.until) &&
               r.stress>=0 && r.stress<1 && r.at>=0 && r.until>=0 &&
               std::abs(double(r.x))<=20000 && std::abs(double(r.y))<=20000;
    }
    using Heights = std::unordered_map<Tile, float, TileHash>;
    using DamageMap = std::unordered_map<Tile, Damage, TileHash>;
    using Origins = std::unordered_map<Tile,std::uint32_t,TileHash>;
    using Splits = std::unordered_set<Patch,PatchHash>;

    inline int axis(float pos) { return static_cast<int>(std::floor(pos / spacing + .5f)); }
    inline float center(int first, int span) { return (first + .5f * (span - 1)) * spacing; }
    inline bool within_placed_water(float dx,float dy,float angle,float scale) {
        if(!(scale>0.f) || !std::isfinite(scale)) return false;
        const float c=std::cos(angle),s=std::sin(angle),limit=512.f*scale+1.f;
        return std::abs(dx*c-dy*s)<=limit && std::abs(dx*s+dy*c)<=limit;
    }
    template<class Sample> bool submerged(int span,Sample sample) {
        // The map samples the center and corners 130 units from a fine tile's
        // center. On a shore the dry portion lies beneath the actual terrain.
        const float margin=span==1 ? 130.f : spacing*.46f*span;
        if(span==1) return sample(0,0) || sample(-margin,-margin) || sample(-margin,margin) ||
                            sample(margin,-margin) || sample(margin,margin);
        return sample(0,0) && sample(-margin,-margin) && sample(-margin,margin) &&
               sample(margin,-margin) && sample(margin,margin);
    }
    // Test the same perimeter as the map generator, only on fine tiles whose
    // inset probes missed the water. Stop where the terrain hides the ice top.
    // A coarse collider may never bridge a dry bank on a single edge sample.
    template<class Sample> bool lakeTerrain(float water,int span,bool visibleOnly,Sample sample) {
        const auto below=[&](float dx,float dy,float z) {
            float ground{};
            if(!sample(dx,dy,ground) || !std::isfinite(ground)) return visibleOnly;
            return ground<z;
        };
        if(submerged(span,[&](float dx,float dy){ return below(dx,dy,water-4.f); })) return true;
        if(span!=1) return false;
        constexpr float edge=spacing*.5f;
        const float top=water+freeboard;
        // LAND grid vertices and triangle crossings can lie between the
        // map's coarse 40-unit probes. Include the 32-unit lattice too.
        constexpr float probes[]{-160,-120,-80,-40,0,40,80,120,
            -128,-96,-64,-32,32,64,96,128};
        for(const float v:probes) {
            if(below(v,-edge,top) || below(edge,v,top) ||
               below(-v,edge,top) || below(-edge,-v,top)) return true;
        }
        return false;
    }
    template<class Sample> bool visibleLakeTerrain(float water,Sample sample) {
        return lakeTerrain(water,1,true,sample);
    }
    inline bool covers(Patch p, Tile t) { return t.x >= p.first.x && t.x < p.first.x+p.size && t.y >= p.first.y && t.y < p.first.y+p.size; }
    // Native projectile contacts are world points. Reject an unrelated sheet or
    // an absent coordinate instead of moving the hit to the middle of the sheet.
    template<class Point> std::optional<Tile> projectileTile(Patch patch,const Point& contact) {
        if (patch.size < 1 || !std::isfinite(contact.x) || !std::isfinite(contact.y) || !std::isfinite(contact.z))
            return {};
        const double x = double(contact.x)/spacing - patch.first.x;
        const double y = double(contact.y)/spacing - patch.first.y;
        if (x < -.5 || y < -.5 || x >= patch.size-.5 || y >= patch.size-.5) return {};
        return Tile{axis(contact.x),axis(contact.y)};
    }
    inline bool overlaps(Patch a, Patch b) {
        return a.first.x < b.first.x+b.size && b.first.x < a.first.x+a.size &&
               a.first.y < b.first.y+b.size && b.first.y < a.first.y+a.size;
    }
    inline bool open(const DamageMap& states, Tile t, double hour) {
        const auto i = states.find(t);
        return i != states.end() && i->second.until > hour;
    }
    // Someone in the water of a hole keeps it from closing over them. Asked
    // before expired damage is erased, so a hole whose time ran out during a
    // wait or a fast travel still opens again for whoever is in it.
    inline bool holdOpen(DamageMap& states, Tile t, double hour) {
        const auto i=states.find(t);
        if(i==states.end() || !(i->second.until>0) || i->second.until>=hour+.10) return false;
        i->second.until=hour+.20;
        return true;
    }
    // A refrozen hole broken open again has no young ice until it closes
    // again: its record goes. Returns the records taken away, so the pieces
    // they reached can be marked again.
    inline std::vector<Refrozen> dropReopened(RefrozenMap& refrozen,const DamageMap& states,double hour) {
        std::vector<Refrozen> dropped;
        std::erase_if(refrozen,[&](const auto& row) {
            if(!open(states,row.first,hour)) return false;
            dropped.push_back(row.second);
            return true;
        });
        return dropped;
    }
    // Animation, projectile, and direct-hit events can report one impact more
    // than once. Keep the strongest confirmed force within the debounce window.
    inline float extra_force(float earlier, float observed) { return std::max(0.f,observed-earlier); }
    inline float residual(Damage d, double hour) {
        return std::max(0.f, d.stress - static_cast<float>(std::max(0.0, hour-d.at)) * 0.20f);
    }
    inline bool cracked(const DamageMap& states,Tile t,double hour) {
        auto i=states.find(t);
        return i!=states.end() && i->second.until<=hour && residual(i->second,hour)>=.23f;
    }
    inline std::optional<CrackPoint> crackMark(const DamageMap& states,Tile tile) {
        const auto it=states.find(tile);
        return it==states.end() ? std::nullopt : it->second.crack;
    }
    inline bool weakAtFoot(const DamageMap& states,Tile tile,double hour,float x,float y) {
        if(!cracked(states,tile,hour)) return false;
        const auto mark=crackMark(states,tile);
        const float dx=x-(tile.x+(mark ? mark->u/255.f-.5f : 0.f))*spacing;
        const float dy=y-(tile.y+(mark ? .5f-mark->v/255.f : 0.f))*spacing;
        // The shipped centered fracture decal's outermost visible branches
        // reach 109.4 world units. Old saves render their decal at tile center.
        constexpr float radius=108.f;
        return dx*dx+dy*dy<=radius*radius;
    }
    enum class WeaponResult { ignored, cracked, opened };
    // Caller coalesces observations of one swing before entering the model.
    // The first normal hit leaves three game hours of visible fracture. Every
    // later normal hit against the weakened sheet rolls once. A true power hit
    // opens the contact location regardless of the previous stress or roll.
    inline WeaponResult weaponStrike(DamageMap& states,Tile tile,bool power,double hour,
                                     std::uint8_t openingBin,PlanarPoint hitXY,float roll01,std::uint8_t style=0) {
        if(!std::isfinite(hour) || hour<0 || openingBin>8 || style>1 ||
            !std::isfinite(hitXY.x) || !std::isfinite(hitXY.y) || open(states,tile,hour))
            return WeaponResult::ignored;
        const bool weakened=cracked(states,tile,hour);
        auto& d=states[tile];
        d.at=hour;
        if(power || (weakened && roll01>=0.f && roll01<.45f)) {
            d.stress=0; d.until=hour+18.; d.bin=openingBin; d.style=style; d.crack.reset();
            return WeaponResult::opened;
        }
        d.stress=.84f; d.until=0;
        if(!weakened || !d.crack) {
            auto encode=[](double value) {
                return static_cast<std::uint8_t>(std::lround(std::clamp(value,0.,1.)*255.));
            };
            d.bin=openingBin; d.style=0;
            d.crack=CrackPoint{encode(.5+double(hitXY.x)/spacing-tile.x),
                               encode(.5-double(hitXY.y)/spacing+tile.y)};
        }
        return WeaponResult::cracked;
    }
    inline bool shockFracture(DamageMap& damage,Tile tile,double at,std::uint8_t bin,PlanarPoint point) {
        if(cracked(damage,tile,at)) return false;
        // Electricity fractures the sheet once. Duplicate beam impacts cannot
        // roll a break, add heat, refresh the timer, or move the first fracture.
        return weaponStrike(damage,tile,false,at,bin,point,1.f)==WeaponResult::cracked;
    }
    template<class Ready> bool mayRetire(Patch old, const std::vector<Patch>& desired,
                                         const DamageMap& damage, double hour, Ready ready) {
        for(int y=0;y<old.size;++y) for(int x=0;x<old.size;++x) {
            const Tile tile{old.first.x+x,old.first.y+y};
            if(open(damage,tile,hour) && ready(Patch{tile,1})) return true;
        }
        return std::ranges::none_of(desired,[&](Patch next){return overlaps(old,next) && !ready(next);});
    }
    inline bool strike(DamageMap& states, Tile t, float strength, double hour, std::uint8_t bin=4, std::uint8_t style=0) {
        if (!(strength > 0) || !std::isfinite(strength) || !std::isfinite(hour) || open(states,t,hour)) return false;
        auto& d = states[t];
        d.stress = residual(d,hour) + strength;
        d.at = hour;
        if (d.stress < 1.f) return false;
        d.stress = 0.f;
        d.until = hour + 18.0;
        d.bin = bin;
        d.style = style;
        d.crack.reset();
        return true;
    }
    // Water queries return the reference plane. Give the sheet a fixed freeboard
    // above it, including when a distant patch covers several near tiles.
    constexpr float mesh_surface_z = 32.099f;
    inline constexpr float surface_z(float water) { return water + freeboard; }
    inline constexpr float origin_z(float water, int span) {
        return surface_z(water) - mesh_surface_z * (.5f * span);
    }
    inline int floor_multiple(int x, int n) { return (x >= 0 ? x / n : -((-x + n - 1) / n)) * n; }
    // A pressure hole removes any old coarse collider spanning the player's
    // tile. Wait until every neighboring ice tile has its own physical support.
    template<class Active,class Pending,class Covered>
    bool pressureHandoffReady(Tile target,Active active,Pending pending,Covered covered) {
        for(int span : {2,4,8}) {
            const Patch old{{floor_multiple(target.x,span),floor_multiple(target.y,span)},span};
            if(pending(old)) return false;
            if(!active(old)) continue;
            for(int y=0;y<span;++y) for(int x=0;x<span;++x) {
                const Tile neighbor{old.first.x+x,old.first.y+y};
                if(neighbor!=target && !covered(neighbor)) return false;
            }
        }
        return true;
    }
    // An actor far from the player stands on a coarse sheet, which cannot open
    // one tile. Its earned break asks for fine tiles there for a while; the
    // sheets join again once nothing renews the request. A few at a time, so
    // a crowd cannot leave the lake in pieces.
    class BorrowedSplits {
    public:
        static constexpr std::size_t most=4;
        bool request(Tile tile,double now,double hold) {
            const auto found=until.find(tile);
            if(found==until.end() && until.size()>=most) return false;
            const bool added=found==until.end();
            until[tile]=now+hold;
            return added;
        }
        // True when a request ended and the cover should be planned again.
        bool release(double now) { return std::erase_if(until,[&](const auto& row){return row.second<=now;})>0; }
        void clear() { until.clear(); }
        bool empty() const { return until.empty(); }
        Splits with(Splits splits) const {
            for(const auto& [tile,end]:until) for(int span : {2,4,8})
                splits.insert({{floor_multiple(tile.x,span),floor_multiple(tile.y,span)},span});
            return splits;
        }
    private:
        std::unordered_map<Tile,double,TileHash> until;
    };
    inline int distance_to(Patch p, Tile player) {
        int dx = std::max({0, p.first.x - player.x, player.x - (p.first.x + p.size - 1)});
        int dy = std::max({0, p.first.y - player.y, player.y - (p.first.y + p.size - 1)});
        return std::max(dx,dy);
    }
    inline std::vector<Patch> cover(const Heights& heights, const DamageMap& states, Tile player, double hour,
                                    const Origins& origins={},const Splits& splits={},const Splits& frontSplits={},
                                    const Splits& previousPlan={}) {
        std::vector<Patch> out;
        if(heights.empty()) return out;
        auto origin=[&](Tile t) { auto i=origins.find(t); return i==origins.end()?0u:i->second; };
        auto divide = [&](auto& self, Patch p) -> void {
            int distance = distance_to(p,player);
            if (distance > radius) return;
            auto first = heights.find(p.first);
            // On a reversal, keep an existing sheet for two extra tiles before
            // splitting it. Never extend into the fine interaction area, past
            // a bank, or across an opening. The outer reach stays unchanged.
            const int splitAt=5+p.size-(previousPlan.contains(p) ? 2 : 0);
            bool solid = first != heights.end() && (p.size == 1 ||
                (distance > splitAt && !splits.contains(p) && !frontSplits.contains(p)));
            for (int y=0;solid && y<p.size;++y) for (int x=0;solid && x<p.size;++x) {
                Tile t{p.first.x+x,p.first.y+y};
                const auto i=heights.find(t);
                solid=i!=heights.end() && std::abs(i->second-first->second)<0.5f &&
                      (p.size==1 || (!open(states,t,hour) && !cracked(states,t,hour) && origin(t)==origin(p.first)));
            }
            if (solid) { out.push_back(p); return; }
            if (p.size==1) return;
            int n=p.size/2;
            for(int y=0;y<2;++y) for(int x=0;x<2;++x) self(self,{{p.first.x+n*x,p.first.y+n*y},n});
        };
        for(int y=floor_multiple(player.y-radius,8);y<=player.y+radius;y+=8)
            for(int x=floor_multiple(player.x-radius,8);x<=player.x+radius;x+=8) divide(divide,{{x,y},8});
        std::sort(out.begin(),out.end(),[&](Patch a,Patch b){
            const int da=distance_to(a,player),db=distance_to(b,player);
            return da != db ? da<db : a<b;
        });
        return out;
    }
}
