#pragma once
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <span>

namespace lake_albedo {
using RGB=std::array<float,3>;
constexpr bool identity(RGB c) { return c==RGB{1,1,1}; }
struct Format { int subsets,partition,rotation,indexSelection,color,alpha,endpointP,subsetP; };
constexpr Format modes[]={
    {3,4,0,0,4,0,1,0},{2,6,0,0,6,0,0,1},{3,6,0,0,5,0,0,0},{2,6,0,0,7,0,1,0},
    {1,0,2,1,5,6,0,0},{1,0,2,0,7,8,0,0},{1,0,0,0,7,7,1,0},{2,6,0,0,5,5,1,0}};
inline unsigned read(const std::uint8_t* b,int bit,int n) {
    return ((unsigned(b[bit/8])|(unsigned(b[bit/8+1])<<8))>>(bit%8))&((1u<<n)-1);
}
inline void write(std::uint8_t* b,int bit,int n,unsigned v) {
    const unsigned mask=((1u<<n)-1)<<(bit%8);
    const auto packed=((unsigned(b[bit/8])|(unsigned(b[bit/8+1])<<8))&~mask)|(v<<(bit%8));
    b[bit/8]=static_cast<std::uint8_t>(packed);
    b[bit/8+1]=static_cast<std::uint8_t>(packed>>8);
}
// BC7 color endpoints are sRGB; indices, partitions, endpoint P bits, alpha
// and interpolation modes are preserved. Rank candidates with the original P
// bit fixed so alpha never changes through a shared endpoint precision bit.
struct Table {
    std::uint8_t value[3][9][3][256]{};
    explicit Table(RGB gains) {
        for(int channel=0;channel<3;++channel) for(int width=4;width<=8;++width)
            for(int precision=0;precision<3;++precision) {
                const bool hasP=precision!=0;
                if(hasP && width==8) continue;
                const int bits=width+int(hasP), count=1<<width;
                auto expand=[&](int k) {
                    const int v=hasP ? (k*2+precision-1) : k;
                    return (v<<(8-bits)) | (v>>(2*bits-8));
                };
                for(int k=0;k<count;++k) {
                    const float s=expand(k)/255.f;
                    const float linear=s<=.04045f ? s/12.92f : std::pow((s+.055f)/1.055f,2.4f);
                    const float out=std::clamp(linear*gains[channel],0.f,1.f);
                    const float target=255*(out<=.0031308f ? 12.92f*out : 1.055f*std::pow(out,1/2.4f)-.055f);
                    int best=std::clamp(int(std::lround(target*(count-1)/255.f)),0,count-1);
                    for(int candidate=std::max(0,best-2),end=std::min(count-1,best+2);candidate<=end;++candidate)
                        if(std::abs(expand(candidate)-target)<std::abs(expand(best)-target)) best=candidate;
                    value[channel][width][precision][k]=static_cast<std::uint8_t>(best);
                }
            }
    }
    void transform(std::uint8_t* b) const {
        if(!b[0]) return;
        const int mode=std::countr_zero(unsigned(b[0]));
        const Format f=modes[mode];
        int bit=mode+1+f.partition;
        const int rotation=f.rotation ? read(b,bit,f.rotation) : 0;
        bit+=f.rotation+f.indexSelection;
        const int endpoints=f.subsets*2;
        const int precisionOffset=bit+endpoints*(f.color*3+f.alpha);
        for(int slot=0;slot<4;++slot) {
            const int width=slot<3 ? f.color : f.alpha;
            const int channel=rotation==0 ? slot : slot==3 ? rotation-1 : slot==rotation-1 ? 3 : slot;
            if(channel<3) for(int i=0;i<endpoints && width;++i) {
                int precision=0;
                if(f.endpointP || f.subsetP)
                    precision=1+int(read(b,precisionOffset+(f.endpointP ? i : i/2),1));
                const int at=bit+width*i;
                write(b,at,width,value[channel][width][precision][read(b,at,width)]);
            }
            bit+=endpoints*width;
        }
    }
};
struct Image { unsigned width{},height{},mips{}; std::size_t bytes{}; };
inline Image header(std::span<const std::uint8_t> b) {
    if(b.size()<148 || std::memcmp(b.data(),"DDS ",4) || std::memcmp(b.data()+84,"DX10",4)) return {};
    auto word=[&](int offset){std::uint32_t v;std::memcpy(&v,b.data()+offset,4);return v;};
    if(word(4)!=124 || word(76)!=32 || word(128)!=99 || word(132)!=3 || word(136)!=0 || word(140)!=1) return {};
    Image image{word(16),word(12),word(28)};
    if(!image.width || !image.height || image.width>8192 || image.height>8192 ||
        !image.mips || image.mips>std::bit_width(std::max(image.width,image.height))) return {};
    for(unsigned i=0;i<image.mips;++i) {
        const auto w=std::max(1u,image.width>>i),h=std::max(1u,image.height>>i);
        image.bytes+=((w+3)/4)*((h+3)/4)*16u;
    }
    return image;
}
}
