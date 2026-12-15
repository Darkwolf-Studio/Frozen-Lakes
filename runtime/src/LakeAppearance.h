#pragma once
namespace RE { class BSGeometry; }
namespace lake_appearance {
    // Game thread, after the settings/provider initialization and periodically.
    void update();
    void observe(RE::BSGeometry* geometry);
}
