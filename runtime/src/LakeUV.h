#pragma once
#include <cmath>
#include <cstdint>

namespace lake_uv {
// Each 16-tile streaming block spans a slightly different distance in texture
// space. Adjacent blocks share their endpoint, including at negative indices.
// The baked distant NIFs use this same projection in build_distant.py.
constexpr std::uint32_t uSeed = 0x38C1, vSeed = 0x970D;
inline double anchor(int index, std::uint32_t seed) {
    std::uint32_t n = (static_cast<std::uint32_t>(index) ^ seed) * 0x9e3779b1u;
    n ^= n >> 16;
    n *= 0x85ebca77u;
    return (static_cast<int>(n >> 23) - 256) / 192.0;
}
inline double coordinate(int index, std::uint32_t seed) {
    const int block = static_cast<int>(std::floor(index / 16.0));
    const double t = (index - block * 16) / 16.0;
    return index * (7.0 / 16.0) + (1.0 - t) * anchor(block,seed) + t * anchor(block+1,seed);
}
}  // namespace lake_uv
