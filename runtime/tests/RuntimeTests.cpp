#include "LakeRuntime.h"

using lake_runtime::Version;

template <std::size_t N>
consteval bool supportedMatrix(const std::array<Version, N>& family) {
    for (const auto& host : family) {
        if (!lake_runtime::supports(host, false) || lake_runtime::supports(host, true)) return false;
        auto executable = host;
        executable[3] = 0;
        if (!lake_runtime::matchesExecutable(host, executable)) return false;
        for (const auto& other : family)
            if (other != host && lake_runtime::matchesExecutable(other, executable)) return false;
    }
    return true;
}

static_assert(supportedMatrix(lake_runtime::legacyHosts));
static_assert(supportedMatrix(lake_runtime::aeHosts));
static_assert(!lake_runtime::supports({1,6,1179,0}, false));  // GOG requires subtype 1.
static_assert(!lake_runtime::supports({1,6,317,0}, false));   // SKSE 2.1.0 has no plugin manager.
static_assert(!lake_runtime::supports({1,6,1170,1}, false));  // Steam requires subtype 0.
static_assert(!lake_runtime::supports({1,7,105,0}, false));
static_assert(!lake_runtime::supports({1,4,15,0}, false));   // Separate VR executable ABI.
static_assert(!lake_runtime::supports({1,9,32,0}, false));   // 32-bit Skyrim.

consteval bool vrMatrix() {
    for (std::uint16_t tag = 0; tag < 16; ++tag) {
        const Version host{1,4,15,tag};
        if (lake_runtime::supports(host, false) || lake_runtime::supportsVR(host, true)) return false;
        if (lake_runtime::supportsVR(host, false) != (tag <= 1)) return false;
        for (std::uint16_t exe = 0; exe < 16; ++exe)
            if (lake_runtime::matchesVRExecutable(host,{1,4,15,exe}) != (tag <= 1 && exe <= 1)) return false;
    }
    for (auto host : lake_runtime::legacyHosts)
        if (lake_runtime::supportsVR(host, false)) return false;
    for (auto host : lake_runtime::aeHosts)
        if (lake_runtime::supportsVR(host, false)) return false;
    return true;
}
static_assert(vrMatrix());
static_assert(!lake_runtime::supportsVR({1,4,14,1}, false));
static_assert(!lake_runtime::supportsVR({1,4,16,1}, false));
static_assert(!lake_runtime::matchesVRExecutable({1,4,15,1}, {1,4,16,0}));
static_assert(!lake_runtime::matchesVRExecutable({1,4,15,1}, {1,6,1170,0}));

int main() {}
