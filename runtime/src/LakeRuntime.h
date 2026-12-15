#pragma once

#include <array>
#include <cstdint>

namespace lake_runtime {
    using Version = std::array<std::uint16_t, 4>;

    // SKSE encodes the store in the low four bits. The GOG executable's
    // version resource, which Address Library uses, has zero in that field.
    // SE's older loaders call Query directly and never read the AE manifest.
    inline constexpr std::array<Version, 10> legacyHosts{{
        {1,5,3,0}, {1,5,16,0}, {1,5,23,0}, {1,5,39,0}, {1,5,50,0},
        {1,5,53,0}, {1,5,62,0}, {1,5,73,0}, {1,5,80,0}, {1,5,97,0}
    }};
    inline constexpr std::array<Version, 12> aeHosts{{
        {1,6,318,0}, {1,6,323,0}, {1,6,342,0}, {1,6,353,0},
        {1,6,629,0}, {1,6,640,0}, {1,6,659,1}, {1,6,1130,0},
        {1,6,1170,0}, {1,6,1179,1}, {1,7,99,0}, {1,7,104,0}
    }};

    template <class T>
    constexpr Version components(const T& v) { return {v[0], v[1], v[2], v[3]}; }

    constexpr bool supports(Version host, bool editor) {
        if (editor) return false;
        for (const auto& version : legacyHosts)
            if (version == host) return true;
        for (const auto& version : aeHosts)
            if (version == host) return true;
        return false;
    }

    // SKSEVR 2.0.12 reports 0x010400F1. The game's version resource
    // and older compatibility checks can use the untagged 0x010400F0.
    inline constexpr std::array<Version, 2> vrHosts{{{1,4,15,1}, {1,4,15,0}}};

    constexpr bool supportsVR(Version host, bool editor) {
        return !editor && (host == vrHosts[0] || host == vrHosts[1]);
    }

    constexpr bool matchesVRExecutable(Version host, Version executable) {
        return supportsVR(host, false) && supportsVR(executable, false);
    }

    constexpr bool matchesExecutable(Version host, const Version& executable) {
        host[3] = 0;
        return host == executable;
    }
}
