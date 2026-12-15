#pragma once
#include <cstdint>

namespace lake_settings {
    struct Tuning {
        float brightness{1}, red{1}, green{1}, blue{1};
        float freezeRate{1}, thawRate{1};
        int winterMonth{11}, springMonth{2}; // Zero-based Skyrim calendar months.
        // How readily ice gives way under the weight of the player and of
        // every other actor: 1 = as it always was, 0 = never under weight.
        float danger{1};
    };

    void init();
    Tuning snapshot() noexcept;
    std::uint32_t appearanceRevision() noexcept;
}
