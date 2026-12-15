#include "../src/LakeAlbedo.h"
#include <chrono>
#include <fstream>
#include <iostream>
#include <iterator>
#include <vector>

int checkBlocks() {
    const lake_albedo::Table original({1,1,1});
    const lake_albedo::Table dim({.55f,.55f,.55f});
    // Exercise every BC7 layout, including its rotation and shared-precision choices.
    for(unsigned mode=0;mode<8;++mode) {
        for(unsigned seed=1;seed<=32;++seed) {
            std::array<std::uint8_t,16> base{};
            for(unsigned i=0;i<base.size();++i) base[i]=static_cast<std::uint8_t>(seed*17+i*29);
            base[0]=static_cast<std::uint8_t>((base[0]&~((2u<<mode)-1u))|(1u<<mode));
            auto unchanged=base;
            original.transform(unchanged.data());
            if(unchanged!=base) return 5;
            auto darker=base;
            dim.transform(darker.data());
            if(darker==base) return 6;
        }
    }
    return 0;
}

int main(int argc,char** argv) {
    if(argc==1) return checkBlocks();
    if(argc!=6) return 1;
    const lake_albedo::RGB color{std::stof(argv[3]),std::stof(argv[4]),std::stof(argv[5])};
    std::ifstream in(argv[1],std::ios::binary);
    if(!in) return 2;
    const std::istreambuf_iterator<char> end;
    std::vector<std::uint8_t> bytes(std::istreambuf_iterator<char>(in),end);
    const auto image=lake_albedo::header(bytes);
    if(!image.bytes || image.bytes+148!=bytes.size()) return 3;
    const auto start=std::chrono::steady_clock::now();
    // Exercise the full encoder even for identity, independently of its runtime bypass.
    const lake_albedo::Table table(color);
    for(std::size_t i=148;i<bytes.size();i+=16) table.transform(bytes.data()+i);
    const auto elapsed=std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count();
    std::ofstream out(argv[2],std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());
    std::cout<<image.width<<"x"<<image.height<<", "<<image.mips<<" mips, "<<elapsed<<" seconds\n";
    return out ? 0 : 4;
}
