#pragma once
#include "LakeModel.h"
#include <initializer_list>
#include <string_view>
#include <unordered_map>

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

    enum class Use { wheel, footing, path };

    // Live sheets passed the collision check when promoted. Other references
    // streaming into their cell must not restart the mill. Moving an actor
    // always requires a fresh collision check, even on a known sheet. A
    // walking path built over a sheet lasts until the ice changes, so it asks
    // the collision always, while the cell loads too.
    template<class Check>
    bool acceptsLiveIce(Use use,bool idle,Check checkCollision) {
        return idle || use==Use::path ? checkCollision() : use==Use::wheel;
    }

    enum class Bird { unknown, generic, waterfowl };

    // Match a species at the end of a race or editor ID, or in the skeleton's
    // own folder. Searching arbitrary substrings also picks up MongooseRace,
    // DuckHunter and every animal in a mod with "Goose" in its root folder.
    inline Bird birdName(const char* name) {
        if(!name)return Bird::unknown;
        std::string_view s(name);
        const auto lower=[](char c) {return c>='A' && c<='Z' ? char(c+32) : c;};
        const auto ends=[&](std::string_view suffix) {
            return s.size()>=suffix.size() && std::equal(suffix.rbegin(),suffix.rend(),s.rbegin(),
                [&](char a,char b){return a==lower(b);});
        };
        const auto trim=[&] {
            const auto end=s.find_last_not_of(" _-/\\0123456789");
            s=s.substr(0,end==s.npos ? 0 : end+1);
        };
        if(ends(".nif")) {
            s.remove_suffix(4);
            if(ends("skeleton"))s.remove_suffix(8);
            trim();
            if(ends("character assets"))s.remove_suffix(16);
        }
        trim();
        if(ends("race")) { s.remove_suffix(4); trim(); }
        const auto word=[&](std::string_view token) {
            if(!ends(token))return false;
            const auto i=s.size()-token.size();
            if(!i)return true;
            const char before=s[i-1];
            return before==' ' || before=='_' || before=='-' || before=='/' || before=='\\' ||
                   (before>='0' && before<='9') || (s[i]>='A' && s[i]<='Z' &&
                   ((before>='a' && before<='z') || lower(s[i+1])==s[i+1]));
        };
        if(word("goose")||word("geese")||word("duck")||word("ducks")||
           word("swan")||word("swans")||word("mallard")||word("mallards"))return Bird::waterfowl;
        if(word("bird")||word("chicken")||word("waterfowl"))return Bird::generic;
        return Bird::unknown;
    }

    // A base name alone is unreliable. Allow it only on a known bird race
    // or bird skeleton, e.g. a duck sharing the chicken animation rig.
    inline bool waterfowl(std::initializer_list<const char*> raceAndModels,const char* baseID,const char* baseName) {
        bool bird=false;
        for(const auto* name:raceAndModels) {
            const auto kind=birdName(name);
            if(kind==Bird::waterfowl)return true;
            bird|=kind==Bird::generic;
        }
        return bird && (birdName(baseID)==Bird::waterfowl || birdName(baseName)==Bird::waterfowl);
    }

    // Discover birds on the existing lake-cell scan. Only keep weak handles,
    // and recheck the resolved reference before any controller queries.
    template<class Handle> class BirdHandles {
        std::unordered_map<typename Handle::native_handle_type,Handle> birds;
    public:
        template<class Actor,class Match> void observe(Actor* actor,Match match) {
            if(!actor || !match(actor))return;
            const auto handle=actor->GetHandle();
            if(handle)birds.try_emplace(handle.native_handle(),handle);
        }
        template<class Match,class Visit> void visit(Match match,Visit visitBird) {
            for(auto it=birds.begin();it!=birds.end();) {
                auto bird=it->second.get();
                if(!bird || !match(bird.get())) {
                    it=birds.erase(it);
                    continue;
                }
                visitBird(bird.get(),it->first);
                ++it;
            }
        }
        void clear() { birds.clear(); }
    };

    // A swimming actor can retain its swim height if ice appeared on load.
    // Place the feet just above collision once and let Havok settle the bird.
    // Never drag a flying bird, a bird under deep ice, or a walker onto it.
    inline std::optional<float> footing(bool swimming,bool walkingRace,float z,std::optional<float> ice) {
        if(!swimming || !walkingRace || !ice || !std::isfinite(*ice) || !std::isfinite(z))return {};
        if(z<*ice-96.f || z>*ice+1.f)return {};
        return *ice+3.f;
    }
    template<class Sample> std::optional<float> birdFooting(float x,float y,Sample surface) {
        const auto center=surface(x,y);
        if(!center || !std::isfinite(*center)) return {};
        for(auto [dx,dy]:std::array<Lake::PlanarPoint,4>{{{14,0},{-14,0},{0,14},{0,-14}}}) {
            const auto support=surface(x+dx,y+dy);
            if(!support || !std::isfinite(*support) || std::abs(*support-*center)>2.f) return {};
        }
        return center;
    }
}

