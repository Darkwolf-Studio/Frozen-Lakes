#pragma once
#include "LakeModel.h"
#include <RE/Skyrim.h>
#include <charconv>
#include <fstream>
#include <sstream>

namespace lake_edges {
struct Edge {
    int variant{}, nx{}, ny{};
    std::array<int,5> front{};
    std::array<RE::TESObjectSTAT*,2> bases{};
    std::string path;
    std::vector<std::vector<Lake::PlanarPoint>> polygons;
    bool covers(Lake::Tile tile,float x,float y) const {
        const float a=x/Lake::spacing-tile.x,b=y/Lake::spacing-tile.y;
        if(!polygons.empty()) return std::ranges::any_of(polygons,[&](const auto& p) {
            return Lake::contourClearance(p,{a,b})>=-.001f;
        });
        const float n=a*nx+b*ny,s=std::clamp((-a*ny+b*nx+.5f)*4.f,0.f,4.f);
        const int i=std::min(3,static_cast<int>(s));
        return n<=(front[i]+(front[i+1]-front[i])*(s-i))/1024.f;
    }
};
using Table=std::unordered_map<Lake::Tile,Edge,Lake::TileHash>;
inline std::unordered_map<RE::FormID,Table> worlds;
inline std::unordered_set<const RE::TESBoundObject*> bases;
inline std::array<Edge,32> frontTemplates;
using FrontMap=std::unordered_map<Lake::Tile,unsigned,Lake::TileHash>;
inline std::unordered_map<RE::FormID,FrontMap> seasonal;

inline std::string meshPath(std::string path) {
    std::replace(path.begin(),path.end(),'/','\\');
    if(_strnicmp(path.c_str(),"meshes\\",7)!=0) path.insert(0,"meshes\\");
    return path;
}
inline bool number(std::string_view text,float& result) {
    const auto [end,err]=std::from_chars(text.data(),text.data()+text.size(),result);
    return err==std::errc{} && end==text.data()+text.size() && std::isfinite(result);
}
inline std::vector<Lake::PlanarPoint> parseContour(const std::string& polygon) {
    std::istringstream points(polygon);
    std::vector<Lake::PlanarPoint> out;
    for(std::string p;std::getline(points,p,';');) {
        const auto comma=p.find(',');
        const std::string_view pair(p);
        Lake::PlanarPoint point;
        if(comma==std::string::npos || !number(pair.substr(0,comma),point.x) ||
           !number(pair.substr(comma+1),point.y)) return {};
        out.push_back(point);
    }
    return out;
}
inline bool loadFronts(RE::TESDataHandler* data) {
    std::ifstream file("Data/SKSE/Plugins/FrozenLakeFronts.tsv");
    seasonal.clear(); frontTemplates={};
    std::size_t count=0;
    for(std::string line;std::getline(file,line);) {
        if(line.empty() || line.front()=='#') continue;
        std::istringstream row(line);
        unsigned key,clear,cracked;
        std::string path,contours;
        if(!(row>>key>>std::hex>>clear>>cracked>>path>>contours) || key>=frontTemplates.size() ||
           (key%16)==0 || (key%16)==15 || frontTemplates[key].bases[0]) return false;
        Edge edge;
        edge.variant=64+key;
        edge.path=meshPath(path);
        edge.bases={data->LookupForm<RE::TESObjectSTAT>(clear,"FrozenLakes.esp"),
                    data->LookupForm<RE::TESObjectSTAT>(cracked,"FrozenLakes.esp")};
        if(!edge.bases[0] || !edge.bases[1]) return false;
        std::istringstream parts(contours);
        for(std::string polygon;std::getline(parts,polygon,'|');) {
            auto points=parseContour(polygon);
            if(points.size()<3) return false;
            edge.polygons.push_back(std::move(points));
        }
        if(edge.polygons.empty()) return false;
        for(auto* base:edge.bases) bases.insert(base);
        frontTemplates[key]=std::move(edge);
        ++count;
    }
    return count==28;
}

inline std::size_t load(RE::TESDataHandler* data) {
    worlds.clear(); bases.clear();
    std::ifstream file("Data/SKSE/Plugins/FrozenLakeEdges.tsv");
    std::string line;
    std::size_t count=0;
    while(std::getline(file,line)) {
        if(line.empty() || line.front()=='#') continue;
        std::istringstream in(line);
        std::string key; Lake::Tile t{}; Edge e{};
        if(!(in>>key>>t.x>>t.y>>e.variant>>e.nx>>e.ny) || e.variant<0 ||
           e.variant>(0xfff-0x803)/2 || std::abs(e.nx)+std::abs(e.ny)!=1) continue;
        for(int& v:e.front) in>>v;
        if(!in) continue;
        const auto bar=key.find('|');
        if(bar==std::string::npos || bar>250) continue;
        RE::FormID world{};
        try {world=data->LookupFormID(static_cast<RE::FormID>(std::stoul(key.substr(bar+1),nullptr,16)),key.substr(0,bar));}
        catch(const std::exception&) {continue;}
        if(!world) continue;
        for(int i=0;i<2;++i) {
            e.bases[i]=data->LookupForm<RE::TESObjectSTAT>(0x802+2*e.variant+i,"FrozenLakes.esp");
            if(e.bases[i]) bases.insert(e.bases[i]);
        }
        e.path=meshPath("Snowrim/Lakes/Outlets/edge_"+std::to_string(e.variant)+".nif");
        if(worlds[world].emplace(t,std::move(e)).second) ++count;
    }
    return count;
}
inline const Edge* outlet(RE::FormID world,Lake::Tile t) {
    auto ws=worlds.find(world);
    if(ws==worlds.end()) return nullptr;
    auto it=ws->second.find(t);
    return it==ws->second.end() ? nullptr : &it->second;
}
inline const Edge* front(RE::FormID world,Lake::Tile t) {
    const auto ws=seasonal.find(world);
    if(ws==seasonal.end()) return nullptr;
    const auto found=ws->second.find(t);
    return found==ws->second.end()?nullptr:&frontTemplates[found->second];
}
inline const Edge* find(RE::FormID world,Lake::Tile t) {
    if(const auto* e=outlet(world,t)) return e;
    return front(world,t);
}
template<class Tiles>
void isolateTiles(const Tiles& tiles,Lake::Splits& splits) {
    for(const auto& entry:tiles)
        for(int size=2;size<=8;size*=2)
            splits.insert({{Lake::floor_multiple(entry.first.x,size),Lake::floor_multiple(entry.first.y,size)},size});
}
inline void isolate(RE::FormID world,Lake::Splits& splits) {
    auto ws=worlds.find(world);
    if(ws!=worlds.end()) isolateTiles(ws->second,splits);
}
}
