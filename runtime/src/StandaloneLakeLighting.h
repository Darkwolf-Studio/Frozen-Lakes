#pragma once

#include <RE/Skyrim.h>
#include <REL/Relocation.h>
#include <spdlog/spdlog.h>
#include <algorithm>
#include <cstdint>
#include <string_view>

namespace lake_lighting {
    namespace detail {
        inline bool ice_diffuse(const char* raw) {
            if (!raw) return false;
            std::string_view path(raw);
            const auto matches = [](std::string_view name, std::string_view expected) {
                return name.size() == expected.size() &&
                    std::equal(name.begin(), name.end(), expected.begin(), [](char a, char b) {
                        if (a == '/') a = '\\';
                        if (a >= 'A' && a <= 'Z') a = static_cast<char>(a + ('a' - 'A'));
                        return a == b;
                    });
            };
            constexpr std::string_view textures = "textures\\";
            if (matches(path.substr(0, textures.size()), textures)) path.remove_prefix(textures.size());
            return matches(path, "snowrim\\lakes\\ice_clear_d.dds") ||
                   matches(path, "snowrim\\lakes\\ice_cracked_d.dds");
        }

        inline bool opaque_lake(const RE::BSRenderPass* pass) {
            using Flag = RE::BSShaderProperty::EShaderPropertyFlag;
            const auto* prop = pass ? pass->shaderProperty : nullptr;
            if (!prop || !prop->flags.all(Flag::kSpecular, Flag::kZBufferWrite, Flag::kTwoSided)) return false;
            const auto* material = static_cast<const RE::BSLightingShaderMaterialBase*>(prop->material);
            if (!material) return false;
            if (material->diffuseTexture && ice_diffuse(material->diffuseTexture->name.c_str())) return true;
            return material->textureSet &&
                ice_diffuse(material->textureSet->GetTexturePath(RE::BSTextureSet::Texture::kDiffuse));
        }

        using SetupGeometry = void(RE::BSShader*, RE::BSRenderPass*, std::uint32_t);
        inline REL::Relocation<SetupGeometry*> next;

        inline void setup_geometry(RE::BSShader* shader, RE::BSRenderPass* pass, std::uint32_t flags) {
            // Desktop BSLightingShader gates SSRParams.w on render flag 0x2.
            // Direct specular and point-light constants stay on their usual path.
            constexpr std::uint32_t skipScreenSpaceReflection = 0x2;
            if (!(flags & skipScreenSpaceReflection) && opaque_lake(pass)) {
                flags |= skipScreenSpaceReflection;
                static const bool reported = (spdlog::info("Lake ice rendered with its screen-space reflection mask disabled"), true);
                (void)reported;
            }
            next(shader, pass, flags);
        }
    }

    inline void install() {
        if (detail::next.address()) return;
        constexpr std::size_t setupGeometrySlot = 6;
        REL::Relocation<std::uintptr_t> table{RE::VTABLE_BSLightingShader[0]};
        // Keep the current implementation, which can already belong to a renderer.
        // Set the forwarding target before publishing our callback.
        detail::next = reinterpret_cast<const std::uintptr_t*>(table.address())[setupGeometrySlot];
        table.write_vfunc(setupGeometrySlot, detail::setup_geometry);
    }
}
