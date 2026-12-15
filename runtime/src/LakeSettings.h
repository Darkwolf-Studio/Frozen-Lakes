#pragma once
#include <cstdint>

namespace lake_settings {
    struct Tuning {
        float brightness{1}, red{1}, green{1}, blue{1};
        float freezeRate{1}, thawRate{1};
        int winterMonth{11}, springMonth{2}; // Zero-based Skyrim calendar months.
    };

    void init();
    Tuning snapshot() noexcept;
    std::uint32_t appearanceRevision() noexcept;
}
