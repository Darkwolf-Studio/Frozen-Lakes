#include "LakeMills.h"
#include <cmath>
#include <limits>
using namespace lake_mills;

int main() {
    const Axle halfMoon{-41837.86f,-58354.58f,798.76f,std::cos(3.65f),-std::sin(3.65f),1.f};
    auto sheet=[](float,float){ return std::optional{612.f}; };
    if (!intersects(halfMoon,sheet)) return 1;
    if (intersects(halfMoon,[](float,float){ return std::optional<float>{}; })) return 2;
    if (intersects(halfMoon,[](float,float){ return std::optional{540.f}; })) return 3;
    if (intersects(halfMoon,[](float,float){ return std::optional{850.f}; })) return 4;
    // Opening the tile at the pivot still leaves the south end icebound.
    if (!intersects(halfMoon,[](float x,float y)->std::optional<float>{
        if (std::round(x/320)==-131 && std::round(y/320)==-183) return 612.f;
        return {};
    })) return 5;
    // Heartwood: only a clipped outlet tile touches the bounding rectangle.
    const Axle heartwood{134303.31f,-94268.51f,10832.09f,std::cos(6.1532f),-std::sin(6.1532f),1.f};
    if (intersects(heartwood,[](float x,float y)->std::optional<float>{
        if (std::round(x/320)!=419 || std::round(y/320)!=-295) return {};
        constexpr int front[]={-915,-527,-160,159,512};
        const float s=(419.5f-x/320)*4.f;
        const int i=s>=4.f ? 3 : static_cast<int>(s);
        if (y/320+295 <= (front[i]+(front[i+1]-front[i])*(s-i))/1024.f) return 10636.f;
        return {};
    })) return 6;
    if (!intersects(heartwood,[](float,float){return std::optional{10636.f};})) return 7;
    Axle custom{0,0,100,0,1,.5f};
    if (!intersects(custom,[](float x,float y)->std::optional<float>{
        if (x>64 && y<-32) return 0.f;
        return {};
    })) return 8;
    if (intersects(custom,[](float x,float)->std::optional<float>{
        if (x>85) return 0.f;
        return {};
    })) return 9;
    custom.scale=std::numeric_limits<float>::quiet_NaN();
    if (intersects(custom,[](float,float){return std::optional{0.f};})) return 10;
}
