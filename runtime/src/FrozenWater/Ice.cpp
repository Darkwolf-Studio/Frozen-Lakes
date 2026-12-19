#include "Base.h"

#include "Ice.h"

#include "Dds.h"
#include "IceMap.h"
#include "SpellIce.h"
#include "WaterTechnique.h"

#include <fstream>
#include <mutex>

namespace
{
    // Must match IceWater.hlsl and FrozenWater/WaterIce.hlsli
    constexpr UINT kFirstTextureSlot = 80;
    constexpr UINT kSamplerSlot = 15;
    constexpr UINT kFieldSlot = 9;
    constexpr UINT kFrameSlot = 13;
    constexpr UINT kPieceSlot = 10;
    constexpr UINT kShoreSlot = 8;
    constexpr UINT kViews = 7;
    constexpr UINT kBoundViews = kViews + 3;  // and the scene behind a piece: its colour, its depth and the game's prepass depth, t87-t89
    constexpr std::size_t kMaxSpellIce = 24;
    constexpr float kThicknessRange = 1.28f;
    constexpr float kSnowRange = 0.5f;
    constexpr float kCellSize = 4096.0f;
    constexpr std::uint32_t kStateSlices = 2;
    constexpr std::uint32_t kLightingTechniqueStart = 0x4800002D;

    struct Field
    {
        float center[2]{};
        float invExtent{};
        float active{};
        std::uint32_t groundSnowKind{};  // 0 none, 1 the land's gamma texture
        float halfTexel{};
        float current{};  // below 0 where the state texture tells the kind of water
        float marsh{};
        std::uint32_t hasShore{};
        std::uint32_t spellIceCount{};
        std::uint32_t pad[2]{};
        std::array<std::array<float, 4>, kMaxSpellIce> spellIce{};  // middle and radius
    };
    static_assert(sizeof(Field) == 48 + kMaxSpellIce * 16);

    struct Frame
    {
        std::array<float, 4> sunDirection{ 0.0f, 0.0f, 1.0f, 0.0f };
        std::array<float, 4> sunLight{};
        std::array<float, 4> ambient{};
        std::uint32_t inputs{};
        std::array<float, 3> tint{ 1.0f, 1.0f, 1.0f };  // Frozen Lakes' own ice colour setting
        std::array<float, 4> screen{};  // the viewport's corner and one over its size, to place a pixel from its own depth
        std::array<float, 4> camera{};  // the place the game's positions are taken from, as the renderer holds it
    };
    static_assert(sizeof(Frame) == 96);

    Ice::Settings gSettings;
    WaterKinds gKinds;
    IceMap gMap;
    Field gField{};
    Frame gFrame{};
    std::vector<std::pair<const RE::BSGeometry*, WaterKind>> gOddWaters;
    std::mutex gSpellIceLock;
    std::vector<RE::ObjectRefHandle> gSpellIce;  // filled as hazards load, on whichever thread loads them

    ID3D11Device* gDevice = nullptr;
    ID3D11DeviceContext* gContext = nullptr;
    std::array<ID3D11PixelShader*, 4> gShaders{};
    std::array<ID3D11PixelShader*, 2> gPieceShaders{};
    std::array<ID3D11PixelShader*, 2> gShoreShaders{};
    std::array<ID3D11ShaderResourceView*, 5> gFields{};
    ID3D11Texture2D* gState = nullptr;
    ID3D11ShaderResourceView* gStateView = nullptr;
    std::uint32_t gStateSize = 0;
    ID3D11SamplerState* gSampler = nullptr;
    ID3D11Buffer* gFieldBuffer = nullptr;
    ID3D11Buffer* gOddBuffer = nullptr;
    ID3D11Buffer* gFrameBuffer = nullptr;
    ID3D11Buffer* gPieceBuffer = nullptr;
    ID3D11Buffer* gShoreBuffer = nullptr;
    ID3D11BlendState* gBlend = nullptr;
    ID3D11BlendState* gOpaque = nullptr;
    std::unordered_map<ID3D11DepthStencilState*, ID3D11DepthStencilState*> gDepthStates;
    RE::NiPointer<RE::NiTexture> gGroundSnow;

    bool gReady = false;
    bool gStateChanged = true;
    bool gInterior = false;
    std::uint32_t gTechnique = 0;
    const RE::BSRenderPass* gPass = nullptr;
    WaterTechnique::Variant gVariant;
    std::uint64_t gLastFrame = 0;
    std::uint32_t gSeenTechniques = 0;
    std::uint32_t gLightingDescriptor = 0;
    const RE::BSRenderPass* gPiecePass = nullptr;
    bool gPieceSpecular = false;
    bool gPieceAlphaTest = false;
    bool gPieceShadow = false;
    // ENB draws the sun's shadow itself and leaves its own data where the game's shadow mask stands: read there, it flecks the ice
    bool gEnb = false;
    bool gPieceSeen = false;
    const RE::BSRenderPass* gShorePass = nullptr;
    bool gShoreSpecular = false;
    // The 5 x 5 cells round the camera: must match FrozenWaterShore in IceShore.hlsl
    struct Shore
    {
        std::array<std::array<float, 4>, 25> cells{};
        std::array<float, 28> heights{};
    };
    static_assert(sizeof(Shore) == 32 * 16);
    Shore gShore{};
    float gShoreLow = 0.0f;
    float gShoreHigh = 0.0f;
    bool gShoreActive = false;
    bool gDrawWater = true;
    std::unordered_map<std::int64_t, std::uint64_t> gPieceCells;  // the cells a Frozen Lakes piece was last drawn in, and when

    std::int64_t CellKey(std::int32_t a_x, std::int32_t a_y)
    {
        return static_cast<std::int64_t>(a_x) << 32 | static_cast<std::uint32_t>(a_y);
    }

    // Frozen Lakes' pieces sit out the depth pass and the opaque pass and are drawn just before the scene's blended decals: the opaque
    // scene copied then holds the bed under them, which they show through their clear ice
    enum class Phase : std::uint8_t
    {
        kNone,
        kDepth,
        kWorld
    };
    Phase gPhase = Phase::kNone;
    struct HeldPass
    {
        RE::BSRenderPass* pass;
        std::uint32_t technique;
        bool alphaTest;
        std::uint32_t flags;
    };
    std::vector<HeldPass> gHeld;
    bool gReplaying = false;
    // Set when a frame's world render ended with pieces still held (the decals' call not reached): from then on the pieces are drawn where the
    // game draws them, so no later frame loses them
    bool gHoldOff = false;
    // The opaque scene and its depth as they stand when the held pieces are drawn: the bed under them
    struct SceneCopy
    {
        ID3D11Texture2D* texture = nullptr;
        ID3D11ShaderResourceView* view = nullptr;
        D3D11_TEXTURE2D_DESC refused{};  // the source the device would not copy: not tried again until the scene's size or format changes
    };
    SceneCopy gSceneCopy;
    SceneCopy gDepthCopy;
    bool gHaveBehind = false;
    // The game's own copy of the depth prepass (the pieces left out of it): the land the main depth may lack, as under ENB, where the land
    // writes its depth in the prepass only
    ID3D11ShaderResourceView* gPrepassDepth = nullptr;
    std::array<std::atomic<float>, 3> gTint{ 1.0f, 1.0f, 1.0f };  // set on the host's thread

    std::filesystem::path SettingsFile()
    {
        return std::filesystem::current_path() / "Data" / "SKSE" / "Plugins" / "FrozenWater.ini";
    }

    // A value the file does not hold, or holds out of its range, keeps the default or its nearest end. Read wide: a game folder whose name the
    // system's code page cannot hold would make a narrowed path throw
    float ReadFloat(std::string_view a_key, float a_default, float a_low, float a_high)
    {
        const std::wstring key(a_key.begin(), a_key.end());
        wchar_t text[64]{};
        GetPrivateProfileStringW(L"Ice", key.c_str(), L"", text, static_cast<DWORD>(std::size(text)), SettingsFile().c_str());
        wchar_t* end = nullptr;
        const float value = std::wcstof(text, &end);
        return end != text && std::isfinite(value) ? std::clamp(value, a_low, a_high) : a_default;
    }

    void ReadSettings()
    {
        const Ice::Settings defaults{};
        gSettings.followClimate = ReadFloat("bFollowClimate", 1.0f, 0.0f, 1.0f) > 0.5f;
        for (const auto& slider : Ice::kSliders)
            gSettings.*slider.field = ReadFloat(slider.key, defaults.*slider.field, slider.low, slider.high);
        SKSE::log::info("settings: {} the climate, warmth {:+.1f} C", gSettings.followClimate ? "following" : "not following", gSettings.warmth);
    }


    // Water records' editor IDs: powerofthree's Tweaks keeps them, the game itself does not for this type
    std::string EditorId(const RE::TESForm* a_form)
    {
        using Get = const char* (*)(std::uint32_t);
        static const Get get = [] {
            const auto tweaks = GetModuleHandleW(L"po3_Tweaks");
            return tweaks ? reinterpret_cast<Get>(GetProcAddress(tweaks, "GetFormEditorID")) : nullptr;
        }();
        const char* name = get ? get(a_form->GetFormID()) : nullptr;
        if (!name || !*name)
            name = a_form->GetFormEditorID();
        return name ? name : "";
    }

    void SortWaters()
    {
        auto* data = RE::TESDataHandler::GetSingleton();
        if (!data)
            return;
        if (!GetModuleHandleW(L"po3_Tweaks"))
            SKSE::log::error("powerofthree's Tweaks is not installed (Nexus 51073): water records are told apart by their names, so hot springs and marshes freeze like lakes without it");
        std::size_t open = 0, flowing = 0;
        for (auto* water : data->GetFormArray<RE::TESWaterForm>()) {
            if (!water)
                continue;
            const std::string editorId = EditorId(water);
            const auto kind = WaterKind::Of({ .editorId = editorId,
                .speed = std::hypot(water->linearVelocity.x, water->linearVelocity.y),
                .hasFlowmap = water->flags.any(RE::TESWaterForm::Flag::kEnableFlowmap),
                .harmful = water->flags.any(RE::TESWaterForm::Flag::kCauseDamage) });
            gKinds.emplace(water, kind);
            open += !kind.freezes;
            flowing += kind.current > 0.0f;
        }
        SKSE::log::info("{} water types: {} never freeze, {} flow", gKinds.size(), open, flowing);
    }

    IceMap::Texel SliderState()
    {
        return { .ice = { gSettings.thickness, gSettings.white, gSettings.snow, gSettings.wet, gSettings.cover }, .floes = gSettings.floes, .kind = {}, .current = 0.0f };
    }

    IceMap::Texel CellState(float a_x, float a_y)
    {
        const auto& texels = gMap.Texels();
        const auto size = static_cast<int>(gMap.Size());
        const auto center = gMap.Center();
        const int x = static_cast<int>(std::floor((a_x - center.x) / kCellSize + static_cast<float>(size) * 0.5f));
        const int y = static_cast<int>(std::floor((a_y - center.y) / kCellSize + static_cast<float>(size) * 0.5f));
        const bool inside = !texels.empty() && x >= 0 && y >= 0 && x < size && y < size;
        if (!gSettings.followClimate)
            return inside && !texels[static_cast<std::size_t>(y) * size + x].kind.freezes ? IceMap::Texel{} : SliderState();
        return inside ? texels[static_cast<std::size_t>(y) * size + x] : IceMap::Texel{};
    }

    // The loaded water shapes the map does not cover: never freezing, small, or of another kind than their cell
    void FindOddWaters()
    {
        gOddWaters.clear();
        auto* waterSystem = RE::TESWaterSystem::GetSingleton();
        if (!waterSystem)
            return;
        const RE::BSSpinLockGuard guard(waterSystem->lock);
        for (const auto& water : waterSystem->waterObjects) {
            if (!water || !water->shape)
                continue;
            const auto kind = gKinds.find(water->waterType);
            if (kind == gKinds.end())
                continue;
            const auto& middle = water->shape->worldBound.center;
            if (!kind->second.freezes || kind->second.puddle || kind->second != CellState(middle.x, middle.y).kind)
                gOddWaters.emplace_back(water->shape.get(), kind->second);
        }
    }

    bool UpdateSpellIce()
    {
        const std::scoped_lock lock(gSpellIceLock);
        if (gSpellIce.empty())
            return std::exchange(gField.spellIceCount, 0u) != 0;

        struct Patch
        {
            RE::NiPointer<RE::NiAVObject> model;
            std::array<float, 4> place;
            float distance;
        };
        std::vector<Patch> patches;
        auto* player = RE::PlayerCharacter::GetSingleton();
        const auto eye = player ? player->GetPosition() : RE::NiPoint3{};
        std::erase_if(gSpellIce, [&](const RE::ObjectRefHandle& a_handle) {
            const auto reference = a_handle.get();
            auto* hazard = reference ? reference->As<RE::Hazard>() : nullptr;
            if (!hazard || hazard->IsDeleted())
                return true;
            const RE::NiPointer<RE::NiAVObject> model(hazard->Get3D());
            if (!model)
                return false;
            const auto& life = hazard->GetHazardRuntimeData();
            const auto& middle = model->worldBound.center;
            const float radius = model->worldBound.radius * SpellIce::GetWidth(life.age, life.lifetime);
            patches.push_back({ model, { middle.x, middle.y, middle.z, radius }, std::hypot(middle.x - eye.x, middle.y - eye.y) - radius });
            return false;
        });
        std::ranges::sort(patches, {}, &Patch::distance);
        // Under water every water draws without ice, so the floes stay in sight there
        auto* waterSystem = RE::TESWaterSystem::GetSingleton();
        const bool iceDrawn = !(waterSystem && waterSystem->playerUnderwater);
        for (std::size_t i = 0; i < patches.size(); ++i)
            patches[i].model->SetAppCulled(iceDrawn && i < kMaxSpellIce && patches[i].place[3] > 0.0f);
        gField.spellIceCount = static_cast<std::uint32_t>(std::min(patches.size(), kMaxSpellIce));
        for (std::size_t i = 0; i < gField.spellIceCount; ++i)
            gField.spellIce[i] = patches[i].place;
        return true;
    }

    // False when the device refused a new texture: the one before stays bound and the upload is tried again at the next frame
    bool UploadStates(std::span<const IceMap::Texel> a_states, std::uint32_t a_size)
    {
        if (!gState || gStateSize != a_size) {
            const D3D11_TEXTURE2D_DESC desc{
                .Width = a_size,
                .Height = a_size,
                .MipLevels = 1,
                .ArraySize = kStateSlices,
                .Format = DXGI_FORMAT_R8G8B8A8_UNORM,
                .SampleDesc = { 1, 0 },
                .Usage = D3D11_USAGE_DEFAULT,
                .BindFlags = D3D11_BIND_SHADER_RESOURCE,
                .CPUAccessFlags = 0,
                .MiscFlags = 0
            };
            ID3D11Texture2D* texture = nullptr;
            ID3D11ShaderResourceView* view = nullptr;
            if (FAILED(gDevice->CreateTexture2D(&desc, nullptr, &texture)) || FAILED(gDevice->CreateShaderResourceView(texture, nullptr, &view))) {
                if (texture)
                    texture->Release();
                SKSE::log::error("the device refused the ice's state texture ({0} x {0})", a_size);
                return false;
            }
            if (gStateView)
                gStateView->Release();
            if (gState)
                gState->Release();
            gState = texture;
            gStateView = view;
            gStateSize = a_size;
        }
        const auto byte = [](float a_value) { return static_cast<std::uint32_t>(std::lround(std::clamp(a_value, 0.0f, 1.0f) * 255.0f)); };
        const auto pack = [&](float a_x, float a_y, float a_z, float a_w) { return byte(a_x) | byte(a_y) << 8 | byte(a_z) << 16 | byte(a_w) << 24; };
        std::array<std::vector<std::uint32_t>, kStateSlices> slices;
        for (const auto& [ice, floes, kind, current] : a_states) {
            slices[0].push_back(pack(ice.thickness / kThicknessRange, ice.white, ice.snow / kSnowRange, ice.cover));
            slices[1].push_back(pack(ice.wet, floes, current, kind.marsh));
        }
        for (UINT slice = 0; slice < kStateSlices; ++slice)
            gContext->UpdateSubresource(gState, slice, nullptr, slices[slice].data(), a_size * 4, 0);
        return true;
    }

    std::array<float, 4> gLinearSun{};
    std::array<float, 4> gLinearSky{};

    // False when the buffer could not be written: it keeps what it held, which a draw must not pair with what changed since
    [[nodiscard]] bool UpdateBuffer(ID3D11Buffer* a_buffer, const void* a_data, std::size_t a_size)
    {
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(gContext->Map(a_buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
            return false;
        std::memcpy(mapped.pData, a_data, a_size);
        gContext->Unmap(a_buffer, 0);
        return true;
    }

    // Whether the field buffer holds the field the state texture was last made for; nothing is drawn with it until it does
    bool gFieldUploaded = false;

    void UploadField()
    {
        gFieldUploaded = UpdateBuffer(gFieldBuffer, &gField, sizeof(gField));
        gStateChanged |= !gFieldUploaded;  // sent again at the next frame
    }

    ID3D11ShaderResourceView* GroundSnowView()
    {
        const auto* texture = gGroundSnow ? static_cast<RE::NiSourceTexture*>(gGroundSnow.get())->rendererTexture : nullptr;
        return texture ? reinterpret_cast<ID3D11ShaderResourceView*>(texture->resourceView) : nullptr;
    }

    // The light that lights the land, and the weather's ambient: what the water's own constants do not hold
    void UpdateLight()
    {
        auto& shaders = RE::BSShaderManager::State::GetSingleton();
        auto* scene = shaders.shadowSceneNode[0];
        auto* sun = scene ? scene->GetRuntimeData().sunLight : nullptr;
        auto* light = sun ? netimmerse_cast<RE::NiDirectionalLight*>(sun->light.get()) : nullptr;
        if (light) {
            const auto& toward = light->GetWorldDirection();
            const auto& data = light->GetLightRuntimeData();
            gFrame.sunDirection = { -toward.x, -toward.y, -toward.z, 0.0f };
            gFrame.sunLight = { data.diffuse.red * data.fade, data.diffuse.green * data.fade, data.diffuse.blue * data.fade, 0.0f };
        }
        // The sky's light on what faces up: the directional ambient's +Z, as the game lights the land
        if (const auto* sky = RE::Sky::GetSingleton()) {
            const auto& ambient = sky->directionalAmbientColors[2][0];
            gFrame.ambient = { ambient.red, ambient.green, ambient.blue, 0.0f };
        }
        // The game adds its sun and sky in gamma space; the shaders add linear light, matched here to the game's sum in full sun
        for (std::size_t c = 0; c < 3; ++c) {
            const float sunGamma = std::max(gFrame.sunLight[c], 0.0f), skyGamma = std::max(gFrame.ambient[c], 0.0f);
            const float sunLinear = std::pow(sunGamma, 2.2f), skyLinear = std::pow(skyGamma, 2.2f);
            const float match = std::pow(sunGamma + skyGamma, 2.2f) / std::max(sunLinear + skyLinear, 1e-6f);
            gLinearSun[c] = sunLinear * match;
            gLinearSky[c] = skyLinear * match;
        }
    }

    // The ice along the shores of the 5 x 5 cells round the camera, as Open Shaders' Frozen Water fills them, and each cell's water height
    void UpdateShore()
    {
        constexpr float climbThin = 10.0f, climbThick = 42.0f, fullThickness = 0.35f, noWater = -1e9f;
        gShore.heights.fill(noWater);
        constexpr std::size_t cameraCell = 25;
        gShoreActive = false;
        gShoreLow = std::numeric_limits<float>::max();
        gShoreHigh = std::numeric_limits<float>::lowest();
        auto* camera = RE::Main::WorldRootCamera();
        if (!camera || gInterior || gField.active <= 0.0f) {
            gShore.cells = {};
            // No collar is drawn now, whatever the buffer still holds
            static_cast<void>(UpdateBuffer(gShoreBuffer, &gShore, sizeof(gShore)));
            return;
        }
        const auto& eye = camera->world.translate;
        const auto cameraX = static_cast<std::int32_t>(std::floor(eye.x / kCellSize)), cameraY = static_cast<std::int32_t>(std::floor(eye.y / kCellSize));
        // The shader reads the cells round this cell, not round the camera of the frame it draws, which may have crossed into the next
        gShore.heights[cameraCell] = static_cast<float>(cameraX);
        gShore.heights[cameraCell + 1] = static_cast<float>(cameraY);
        const auto now = GetTickCount64();
        for (std::int32_t y = 0; y < 5; ++y) {
            for (std::int32_t x = 0; x < 5; ++x) {
                const std::int32_t cellX = cameraX + x - 2, cellY = cameraY + y - 2;
                const auto [ice, floes, kind, current] = CellState((static_cast<float>(cellX) + 0.5f) * kCellSize, (static_cast<float>(cellY) + 0.5f) * kCellSize);
                const float climb = std::lerp(climbThin, climbThick, std::clamp(ice.thickness / fullThickness, 0.0f, 1.0f));
                const std::size_t i = static_cast<std::size_t>(y * 5 + x);
                // Inside Frozen Lakes a bank is snowed only in a cell where its ice was drawn lately: it decides which lakes are frozen
                const auto seen = gPieceCells.find(CellKey(cellX, cellY));
                const bool lakeIce = gDrawWater || (seen != gPieceCells.end() && now - seen->second < 10000);
                const float cover = lakeIce ? std::clamp(ice.cover * 4.0f, 0.0f, 1.0f) : 0.0f;
                gShore.cells[i] = { cover, ice.snow / kSnowRange, ice.wet, climb * (1.0f - 0.6f * ice.wet) };
                const auto height = gMap.WaterHeight(cellX, cellY);
                if (!height)
                    continue;
                gShore.heights[i] = *height;
                if (cover > 0.0f) {
                    gShoreActive = true;
                    gShoreLow = std::min(gShoreLow, *height);
                    gShoreHigh = std::max(gShoreHigh, *height);
                }
            }
        }
        // A collar not sent is not drawn this frame: the next one sends it again
        gShoreActive = UpdateBuffer(gShoreBuffer, &gShore, sizeof(gShore)) && gShoreActive;
    }

    // Once a frame, at the first water drawn: the map, the spell ice and the light
    void UpdateFrame()
    {
        const std::uint64_t now = GetTickCount64();
        if (now - gLastFrame < 8)
            return;
        gLastFrame = now;
        auto* tes = RE::TES::GetSingleton();
        const bool interior = tes && tes->interiorCell;
        gStateChanged |= std::exchange(gInterior, interior) != interior;
        const bool mapChanged = gMap.Update(gSettings.warmth, gKinds);
        gStateChanged |= gSettings.followClimate && mapChanged;
        const bool snowReady = GroundSnowView() != nullptr;
        gStateChanged |= snowReady != (gField.groundSnowKind != 0);
        FindOddWaters();
        const bool spellIceChanged = UpdateSpellIce();
        UpdateLight();
        UpdateShore();
        if (!std::exchange(gStateChanged, false)) {
            if (spellIceChanged)
                UploadField();
            return;
        }

        const bool mapped = gSettings.followClimate && !gMap.Texels().empty();
        const bool frozen = !gInterior && (mapped || !gSettings.followClimate);
        const IceMap::Texel everywhere = gSettings.followClimate ? IceMap::Texel{} : SliderState();
        if (!(mapped ? UploadStates(gMap.Texels(), gMap.Size()) : UploadStates({ &everywhere, 1 }, 1))) {
            // The field sent before was for the state the texture no longer holds
            gFieldUploaded = false;
            gStateChanged = true;
            return;
        }
        const float size = static_cast<float>(std::max(gStateSize, 1u));
        const auto center = gMap.Center();
        gField.center[0] = mapped ? center.x : 0.0f;
        gField.center[1] = mapped ? center.y : 0.0f;
        gField.invExtent = mapped ? 1.0f / (size * kCellSize) : 0.0f;
        gField.active = frozen ? 1.0f : 0.0f;
        gField.groundSnowKind = snowReady ? 1u : 0u;
        gField.halfTexel = 0.5f / size;
        gField.current = -1.0f;
        gField.marsh = 0.0f;
        gField.hasShore = 1;
        UploadField();
    }

    ID3D11DepthStencilState* TestOnly(ID3D11DepthStencilState* a_state)
    {
        auto& kept = gDepthStates[a_state];
        if (kept)
            return kept;
        D3D11_DEPTH_STENCIL_DESC desc{};
        if (a_state) {
            // Held for good, so its address never comes back as another state's while it keys our copy
            a_state->AddRef();
            a_state->GetDesc(&desc);
        } else {
            desc.DepthEnable = TRUE;
            desc.DepthFunc = D3D11_COMPARISON_LESS;
        }
        // The ice lies exactly on the water just drawn
        desc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
        desc.StencilWriteMask = 0;
        if (desc.DepthFunc == D3D11_COMPARISON_LESS)
            desc.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
        else if (desc.DepthFunc == D3D11_COMPARISON_GREATER)
            desc.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;
        gDevice->CreateDepthStencilState(&desc, &kept);
        return kept;
    }

    // The frame's light as the shaders take it: linear, matched to the game's gamma sum. False when it could not be sent
    [[nodiscard]] bool UploadFrame()
    {
        Frame linear = gFrame;
        linear.sunLight = gLinearSun;
        linear.ambient = gLinearSky;
        linear.tint = { gTint[0].load(std::memory_order_relaxed), gTint[1].load(std::memory_order_relaxed), gTint[2].load(std::memory_order_relaxed) };
        // The camera from the renderer itself: a device wrapper's (ENB's) own shaders may bind another frame buffer where the game's stands
        const auto eye = RE::BSGraphics::RendererShadowState::GetSingleton()->GetRuntimeData().posAdjust.getEye();
        linear.camera = { eye.x, eye.y, eye.z, 0.0f };
        D3D11_VIEWPORT viewport{};
        UINT viewports = 1;
        gContext->RSGetViewports(&viewports, &viewport);
        if (viewports == 1 && viewport.Width > 0.0f && viewport.Height > 0.0f)
            linear.screen = { viewport.TopLeftX, viewport.TopLeftY, 1.0f / viewport.Width, 1.0f / viewport.Height };
        return UpdateBuffer(gFrameBuffer, &linear, sizeof(linear));
    }

    // What the game had bound in the slots our draw takes, put back right after it
    struct Bindings
    {
        ID3D11PixelShader* shader = nullptr;
        // A shader bound with class instances is disabled when put back without them
        std::array<ID3D11ClassInstance*, D3D11_SHADER_MAX_INTERFACES> instances{};
        UINT instanceCount = D3D11_SHADER_MAX_INTERFACES;
        std::array<ID3D11ShaderResourceView*, kBoundViews> views{};
        ID3D11SamplerState* sampler = nullptr;
        std::array<ID3D11Buffer*, 4> buffers{};  // b9, b10, b13, b8
        ID3D11BlendState* blend = nullptr;
        std::array<float, 4> factor{};
        UINT mask = 0;
        ID3D11DepthStencilState* depth = nullptr;
        UINT stencil = 0;

        Bindings()
        {
            gContext->PSGetShader(&shader, instances.data(), &instanceCount);
            instanceCount = std::min<UINT>(instanceCount, D3D11_SHADER_MAX_INTERFACES);
            gContext->PSGetShaderResources(kFirstTextureSlot, kBoundViews, views.data());
            gContext->PSGetSamplers(kSamplerSlot, 1, &sampler);
            gContext->PSGetConstantBuffers(kFieldSlot, 1, &buffers[0]);
            gContext->PSGetConstantBuffers(kPieceSlot, 1, &buffers[1]);
            gContext->PSGetConstantBuffers(kFrameSlot, 1, &buffers[2]);
            gContext->PSGetConstantBuffers(kShoreSlot, 1, &buffers[3]);
            gContext->OMGetBlendState(&blend, factor.data(), &mask);
            gContext->OMGetDepthStencilState(&depth, &stencil);
        }

        ~Bindings()
        {
            gContext->PSSetShader(shader, instanceCount ? instances.data() : nullptr, instanceCount);
            gContext->PSSetShaderResources(kFirstTextureSlot, kBoundViews, views.data());
            gContext->PSSetSamplers(kSamplerSlot, 1, &sampler);
            gContext->PSSetConstantBuffers(kFieldSlot, 1, &buffers[0]);
            gContext->PSSetConstantBuffers(kPieceSlot, 1, &buffers[1]);
            gContext->PSSetConstantBuffers(kFrameSlot, 1, &buffers[2]);
            gContext->PSSetConstantBuffers(kShoreSlot, 1, &buffers[3]);
            gContext->OMSetBlendState(blend, factor.data(), mask);
            gContext->OMSetDepthStencilState(depth, stencil);
            for (IUnknown* held : std::initializer_list<IUnknown*>{ shader, sampler, buffers[0], buffers[1], buffers[2], buffers[3], blend, depth })
                if (held)
                    held->Release();
            for (auto* view : views)
                if (view)
                    view->Release();
            for (UINT i = 0; i < instanceCount; ++i)
                if (instances[i])
                    instances[i]->Release();
        }

        Bindings(const Bindings&) = delete;
        Bindings& operator=(const Bindings&) = delete;
    };

    // Our pixel shader and what it reads, over the slots the game's own shaders leave free
    void BindIce(ID3D11PixelShader* a_shader, ID3D11Buffer* a_field, ID3D11ShaderResourceView* a_state, bool a_behind)
    {
        const std::array<ID3D11ShaderResourceView*, kBoundViews> views{ gFields[0], gFields[1], gFields[2], gFields[3], a_state, gFields[4], GroundSnowView(),
            a_behind ? gSceneCopy.view : nullptr, a_behind ? gDepthCopy.view : nullptr, a_behind ? gPrepassDepth : nullptr };
        gContext->PSSetShader(a_shader, nullptr, 0);
        gContext->PSSetShaderResources(kFirstTextureSlot, kBoundViews, views.data());
        gContext->PSSetSamplers(kSamplerSlot, 1, &gSampler);
        gContext->PSSetConstantBuffers(kFieldSlot, 1, &a_field);
        gContext->PSSetConstantBuffers(kPieceSlot, 1, &gPieceBuffer);
        gContext->PSSetConstantBuffers(kFrameSlot, 1, &gFrameBuffer);
        gContext->PSSetConstantBuffers(kShoreSlot, 1, &gShoreBuffer);
    }

    // The shape just drawn, drawn once more with the game's vertex shader and buffers still bound and our pixel shader
    void Redraw(const RE::BSRenderPass* a_pass, ID3D11PixelShader* a_shader, ID3D11Buffer* a_field, ID3D11ShaderResourceView* a_state, ID3D11BlendState* a_blend, bool a_behind)
    {
        auto* shape = a_pass->geometry ? a_pass->geometry->AsTriShape() : nullptr;
        // Redrawn whole from its first index, so never a shape the game draws in parts: a body's segments or distant land's cells
        if (netimmerse_cast<RE::BSSubIndexTriShape*>(shape) || netimmerse_cast<RE::BSMultiIndexTriShape*>(shape))
            return;
        const std::uint32_t indices = shape ? shape->GetTrishapeRuntimeData().triangleCount * 3u : 0u;
        if (!indices || !a_shader)
            return;
        const Bindings saved;
        BindIce(a_shader, a_field, a_state, a_behind);
        gContext->OMSetBlendState(a_blend, nullptr, 0xFFFFFFFF);
        gContext->OMSetDepthStencilState(TestOnly(saved.depth), saved.stencil);
        gContext->DrawIndexed(indices, 0, 0);
    }

    void DrawIce(const RE::BSRenderPass* a_pass)
    {
        // Never freezing water shows only a spell's ice; a water of another kind than its cell has its own
        const auto odd = std::ranges::find(gOddWaters, a_pass->geometry, &std::pair<const RE::BSGeometry*, WaterKind>::first);
        const bool isOdd = odd != gOddWaters.end();
        ID3D11Buffer* field = gFieldBuffer;
        // Water whose field could not be sent keeps the game's own look this frame
        if (!gFieldUploaded)
            return;
        if (isOdd) {
            Field own = gField;
            own.current = odd->second.current;
            own.marsh = odd->second.marsh;
            own.hasShore = !odd->second.puddle;
            if (!UpdateBuffer(gOddBuffer, &own, sizeof(own)))
                return;
            field = gOddBuffer;
        }
        gFrame.inputs = gVariant.inputs;
        if (!UploadFrame())
            return;
        Redraw(a_pass, gShaders[static_cast<std::size_t>(gVariant.shader)], field, isOdd && !odd->second.freezes ? nullptr : gStateView, gBlend, false);
    }

    // A Frozen Lakes piece, told by its diffuse texture: one of the two ice textures Frozen Lakes ships, clear or cracked
    enum class Piece : std::uint8_t
    {
        None,
        Clear,
        Cracked
    };
    Piece gPiece = Piece::None;

    Piece PieceOf(const RE::BSRenderPass* a_pass)
    {
        const auto* property = a_pass->shaderProperty;
        const auto* material = property ? static_cast<const RE::BSLightingShaderMaterialBase*>(property->material) : nullptr;
        const auto* diffuse = material ? material->diffuseTexture.get() : nullptr;
        if (!diffuse)
            return Piece::None;
        // Keyed by the texture with its name, as a freed texture's address can come back with another name
        static std::unordered_map<const RE::NiSourceTexture*, std::pair<const char*, Piece>> known;
        const char* name = diffuse->name.c_str();
        auto& kept = known[diffuse];
        if (kept.first != name) {
            std::string path = WaterKind::Lower(name ? name : "");
            std::ranges::replace(path, '/', '\\');
            // The name as written, with or without the folders above Textures' own
            std::string_view file = path;
            for (const std::string_view folder : { "\\", "data\\", "textures\\" })
                if (file.starts_with(folder))
                    file.remove_prefix(folder.size());
            kept = { name, file == "snowrim\\lakes\\ice_clear_d.dds"     ? Piece::Clear :
                           file == "snowrim\\lakes\\ice_cracked_d.dds" ? Piece::Cracked :
                                                                         Piece::None };
        }
        return kept.second;
    }

    // The holes Frozen Lakes says froze over round a piece (`FrozenLakesNewIce`, four floats each: the game hour it closed, its middle
    // and radius in world units): each as its middle, radius and the game hours since, -1 hours where there is none
    void NewIce(const RE::BSGeometry* a_geometry, std::span<std::array<float, 4>, 4> a_holes)
    {
        static const RE::BSFixedString name{ "FrozenLakesNewIce" };
        std::ranges::fill(a_holes, std::array<float, 4>{ 0.0f, 0.0f, 0.0f, -1.0f });
        const auto* calendar = RE::Calendar::GetSingleton();
        // LakeIce.hlsli's NewIceHours: by then the young ice is the sheet round it
        constexpr float newIceHours = 48.0f;
        const RE::NiAVObject* node = a_geometry;
        for (int depth = 0; calendar && node && depth < 4; ++depth, node = node->parent) {
            const auto* data = node->GetExtraData<RE::NiFloatsExtraData>(name);
            if (!data || data->size < 4 || !data->value)
                continue;
            const float now = calendar->GetHoursPassed();
            std::size_t count = 0;
            for (std::uint32_t i = 0; i + 4 <= data->size && count < a_holes.size(); i += 4) {
                const float* hole = data->value + i;
                const float since = now - hole[0];
                if (std::isfinite(since) && since >= 0.0f && since < newIceHours && hole[3] > 0.0f && std::isfinite(hole[1]) && std::isfinite(hole[2]))
                    a_holes[count++] = { hole[1], hole[2], hole[3], since };
            }
            return;
        }
    }

    // A held piece's own draw runs our pixel shader in place of its mod's: one draw, and every target it does not write (ENB's own) keeps
    // the lake bed's, so nothing of the tile's material is left under the ice. The game's own bindings come back at its RestoreGeometry.
    std::optional<Bindings> gSwapped;

    bool PreparePiece(const RE::BSRenderPass* a_pass)
    {
        std::array<std::array<float, 4>, 5> data{};
        const auto& middle = a_pass->geometry->worldBound.center;
        data[0] = { gPiece == Piece::Cracked ? 1.0f : 0.0f, middle.x, middle.y, 0.0f };
        NewIce(a_pass->geometry, std::span<std::array<float, 4>, 4>(data.data() + 1, 4));
        // A piece the game blends keeps its mod's own look: our draw is opaque
        ID3D11BlendState* blend = nullptr;
        gContext->OMGetBlendState(&blend, nullptr, nullptr);
        D3D11_BLEND_DESC blendDesc{};
        if (blend) {
            blend->GetDesc(&blendDesc);
            blend->Release();
        }
        // Nor does one whose field or own data could not be sent
        if (blendDesc.RenderTarget[0].BlendEnable || !gFieldUploaded || !UpdateBuffer(gPieceBuffer, data.data(), sizeof(data)))
            return false;
        const bool behind = gReplaying && gHaveBehind;
        gFrame.inputs = (gPieceAlphaTest ? WaterTechnique::kAlphaTest : 0) | (behind ? WaterTechnique::kBehind : 0) | (gPieceShadow ? WaterTechnique::kShadowMask : 0);
        gFrame.inputs |= behind && gPrepassDepth ? WaterTechnique::kPrepassDepth : 0;
        return UploadFrame();
    }

    void DrawPiece(const RE::BSRenderPass* a_pass)
    {
        if (PreparePiece(a_pass))
            Redraw(a_pass, gPieceShaders[gPieceSpecular ? 1 : 0], gFieldBuffer, gStateView, gOpaque, gReplaying && gHaveBehind);
    }

    void SwapPiece(const RE::BSRenderPass* a_pass)
    {
        if (!PreparePiece(a_pass))
            return;
        gSwapped.emplace();
        BindIce(gPieceShaders[gPieceSpecular ? 1 : 0], gFieldBuffer, gStateView, gHaveBehind);
    }

    // A piece of land near frozen water: its collar of snow, blended over the land just drawn
    void DrawShore(const RE::BSRenderPass* a_pass)
    {
        gFrame.inputs = 0;
        if (gFieldUploaded && UploadFrame())
            Redraw(a_pass, gShoreShaders[gShoreSpecular ? 1 : 0], gFieldBuffer, gStateView, gBlend, false);
    }

    struct SetupTechnique
    {
        static bool thunk(RE::BSShader* a_shader, std::uint32_t a_technique)
        {
            const bool result = func(a_shader, a_technique);
            gTechnique = WaterTechnique::Descriptor(a_technique);
            if (gReady) {
                UpdateFrame();
                // The first few techniques in the log tell that the game's numbering is the one WaterTechnique.h reads
                if (gSeenTechniques < 24 && ++gSeenTechniques)
                    SKSE::log::info("water technique {:08X}, descriptor {:08X}: our shader {}", a_technique, gTechnique, WaterTechnique::Of(gTechnique).shader);
            }
            return result;
        }
        static inline REL::Relocation<decltype(thunk)> func;
    };

    struct SetupGeometry
    {
        static void thunk(RE::BSShader* a_shader, RE::BSRenderPass* a_pass, std::uint32_t a_flags)
        {
            func(a_shader, a_pass, a_flags);
            gPass = nullptr;
            if (!gReady || !gDrawWater || !a_pass || (gField.active <= 0.0f && gField.spellIceCount == 0))
                return;
            gVariant = WaterTechnique::Of(gTechnique);
            if (gVariant.shader >= 0)
                gPass = a_pass;
        }
        static inline REL::Relocation<decltype(thunk)> func;
    };

    struct RestoreGeometry
    {
        static void thunk(RE::BSShader* a_shader, RE::BSRenderPass* a_pass, std::uint32_t a_flags)
        {
            if (gPass && gPass == a_pass)
                DrawIce(a_pass);
            gPass = nullptr;
            func(a_shader, a_pass, a_flags);
        }
        static inline REL::Relocation<decltype(thunk)> func;
    };

    struct LightingSetupTechnique
    {
        static bool thunk(RE::BSShader* a_shader, std::uint32_t a_technique)
        {
            const bool result = func(a_shader, a_technique);
            gLightingDescriptor = a_technique - kLightingTechniqueStart;
            return result;
        }
        static inline REL::Relocation<decltype(thunk)> func;
    };

    struct LightingSetupGeometry
    {
        static void thunk(RE::BSShader* a_shader, RE::BSRenderPass* a_pass, std::uint32_t a_flags)
        {
            func(a_shader, a_pass, a_flags);
            gPiecePass = nullptr;
            gShorePass = nullptr;
            constexpr std::uint32_t specular = 0x200, rimLighting = 0x800, ambientSpecular = 0x20000;
            const bool specularOut = (gLightingDescriptor & (specular | rimLighting | ambientSpecular)) != 0;
            // The landscape (techniques 8 and 19) within the collar's reach of frozen water: the vertex outputs IceShore.hlsl reads
            const std::uint32_t lightingTechnique = (gLightingDescriptor >> 24) & 0x3F;
            if (gReady && a_pass && a_pass->geometry && (lightingTechnique == 8 || lightingTechnique == 19)) {
                UpdateFrame();
                const auto& bound = a_pass->geometry->worldBound;
                if (gShoreActive && bound.center.z - bound.radius < gShoreHigh + 75.0f && bound.center.z + bound.radius > gShoreLow - 45.0f) {
                    gShorePass = a_pass;
                    gShoreSpecular = specularOut;
                }
                return;
            }
            // Only the plain technique of an unskinned shape: the vertex outputs IcePiece.hlsl reads
            constexpr std::uint32_t skinned = 0x2, modelSpaceNormals = 0x4, projectedUV = 0x8000, worldMap = 0x40000, technique = 0x3F000000;
            if (!gReady || !a_pass || !a_pass->geometry || (gLightingDescriptor & (skinned | modelSpaceNormals | projectedUV | worldMap | technique)))
                return;
            gPiece = PieceOf(a_pass);
            if (gPiece == Piece::None)
                return;
            // A frozen lake can be in sight with no open water drawn: the light and the map are brought up here too
            UpdateFrame();
            gPieceSpecular = specularOut;
            constexpr std::uint32_t alphaTest = 0x100000;
            gPieceAlphaTest = (gLightingDescriptor & alphaTest) != 0;
            constexpr std::uint32_t shadowMask = 0x4000;
            gPieceShadow = !gEnb && (gLightingDescriptor & shadowMask) != 0;
            // A held piece's own draw becomes ours; one the game draws in its pass is drawn again over it
            if (gReplaying)
                SwapPiece(a_pass);
            else
                gPiecePass = a_pass;
            const auto& bound = a_pass->geometry->worldBound;
            const auto cell = [](float a_units) { return static_cast<std::int32_t>(std::floor(a_units / kCellSize)); };
            for (std::int32_t y = cell(bound.center.y - bound.radius); y <= cell(bound.center.y + bound.radius); ++y)
                for (std::int32_t x = cell(bound.center.x - bound.radius); x <= cell(bound.center.x + bound.radius); ++x)
                    gPieceCells[CellKey(x, y)] = GetTickCount64();
            if (!std::exchange(gPieceSeen, true))
                SKSE::log::info("Frozen Lakes' ice is drawn as this ice (descriptor {:08X})", gLightingDescriptor);
        }
        static inline REL::Relocation<decltype(thunk)> func;
    };

    struct LightingRestoreGeometry
    {
        static void thunk(RE::BSShader* a_shader, RE::BSRenderPass* a_pass, std::uint32_t a_flags)
        {
            gSwapped.reset();
            if (gPiecePass && gPiecePass == a_pass)
                DrawPiece(a_pass);
            else if (gShorePass && gShorePass == a_pass)
                DrawShore(a_pass);
            gPiecePass = nullptr;
            gShorePass = nullptr;
            func(a_shader, a_pass, a_flags);
        }
        static inline REL::Relocation<decltype(thunk)> func;
    };

    struct HazardLoad3D
    {
        static RE::NiAVObject* thunk(RE::Hazard* a_hazard, bool a_background)
        {
            const auto* base = a_hazard ? a_hazard->GetBaseObject() : nullptr;
            const auto* model = base ? base->As<RE::TESModel>() : nullptr;
            if (model && model->GetModel() && SpellIce::IsIceFloe(model->GetModel())) {
                const auto handle = a_hazard->GetHandle();
                const std::scoped_lock lock(gSpellIceLock);
                if (std::ranges::find(gSpellIce, handle) == gSpellIce.end())
                    gSpellIce.push_back(handle);
            }
            return func(a_hazard, a_background);
        }
        static inline REL::Relocation<decltype(thunk)> func;
    };

    bool IsPiece(const RE::BSRenderPass* a_pass)
    {
        return a_pass->geometry && netimmerse_cast<RE::BSLightingShaderProperty*>(a_pass->shaderProperty) && PieceOf(a_pass) != Piece::None;
    }

    // Every pass the game's batches draw: a piece's is left out of the depth pass and held in the opaque pass
    struct RenderPass
    {
        static void thunk(RE::BSRenderPass* a_pass, std::uint32_t a_technique, bool a_alphaTest, std::uint32_t a_flags)
        {
            if (!gHoldOff && gPhase != Phase::kNone && a_pass && IsPiece(a_pass)) {
                if (gPhase == Phase::kWorld)
                    gHeld.push_back({ a_pass, a_technique, a_alphaTest, a_flags });
                return;
            }
            func(a_pass, a_technique, a_alphaTest, a_flags);
        }
        static inline REL::Relocation<decltype(thunk)> func;
    };

    DXGI_FORMAT DepthTypeless(DXGI_FORMAT a_format)
    {
        switch (a_format) {
        case DXGI_FORMAT_D24_UNORM_S8_UINT:
            return DXGI_FORMAT_R24G8_TYPELESS;
        case DXGI_FORMAT_D32_FLOAT_S8X24_UINT:
            return DXGI_FORMAT_R32G8X24_TYPELESS;
        case DXGI_FORMAT_D32_FLOAT:
            return DXGI_FORMAT_R32_TYPELESS;
        case DXGI_FORMAT_D16_UNORM:
            return DXGI_FORMAT_R16_TYPELESS;
        default:
            return a_format;
        }
    }

    DXGI_FORMAT DepthView(DXGI_FORMAT a_typeless)
    {
        switch (a_typeless) {
        case DXGI_FORMAT_R24G8_TYPELESS:
            return DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
        case DXGI_FORMAT_R32G8X24_TYPELESS:
            return DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
        case DXGI_FORMAT_R32_TYPELESS:
            return DXGI_FORMAT_R32_FLOAT;
        case DXGI_FORMAT_R16_TYPELESS:
            return DXGI_FORMAT_R16_UNORM;
        default:
            return DXGI_FORMAT_UNKNOWN;
        }
    }

    // A copy of the target or depth bound now, made again only when its size or format changes
    bool CopyOf(ID3D11View* a_bound, SceneCopy& a_copy, bool a_depth)
    {
        ID3D11Resource* resource = nullptr;
        a_bound->GetResource(&resource);
        ID3D11Texture2D* source = nullptr;
        if (resource) {
            resource->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&source));
            resource->Release();
        }
        if (!source)
            return false;
        D3D11_TEXTURE2D_DESC desc{};
        source->GetDesc(&desc);
        desc.Format = a_depth ? DepthTypeless(desc.Format) : desc.Format;
        D3D11_TEXTURE2D_DESC kept{};
        if (a_copy.texture)
            a_copy.texture->GetDesc(&kept);
        const auto same = [](const D3D11_TEXTURE2D_DESC& a_one, const D3D11_TEXTURE2D_DESC& a_other) {
            return a_one.Width == a_other.Width && a_one.Height == a_other.Height && a_one.Format == a_other.Format && a_one.MipLevels == a_other.MipLevels;
        };
        bool ok = desc.SampleDesc.Count == 1 && desc.ArraySize == 1;
        if (ok && a_copy.refused.Width != 0 && same(a_copy.refused, desc)) {
            source->Release();
            return false;
        }
        if (ok && (!a_copy.texture || !same(kept, desc))) {
            if (a_copy.view)
                a_copy.view->Release();
            if (a_copy.texture)
                a_copy.texture->Release();
            a_copy.texture = nullptr;
            a_copy.view = nullptr;
            desc.Usage = D3D11_USAGE_DEFAULT;
            desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            desc.CPUAccessFlags = 0;
            desc.MiscFlags = 0;
            D3D11_SHADER_RESOURCE_VIEW_DESC view{};
            view.Format = a_depth ? DepthView(desc.Format) : desc.Format;
            view.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            view.Texture2D = { 0, 1 };
            ok = view.Format != DXGI_FORMAT_UNKNOWN && SUCCEEDED(gDevice->CreateTexture2D(&desc, nullptr, &a_copy.texture)) &&
                 SUCCEEDED(gDevice->CreateShaderResourceView(a_copy.texture, &view, &a_copy.view));
            a_copy.refused = ok ? D3D11_TEXTURE2D_DESC{} : desc;
            if (!ok)
                SKSE::log::warn("the scene behind the ice could not be copied ({} x {}, format {})", desc.Width, desc.Height, static_cast<int>(desc.Format));
        }
        if (ok && a_copy.view)
            gContext->CopyResource(a_copy.texture, source);
        source->Release();
        return ok && a_copy.view;
    }

    void TakeBehind()
    {
        ID3D11RenderTargetView* target = nullptr;
        ID3D11DepthStencilView* depth = nullptr;
        gContext->OMGetRenderTargets(1, &target, &depth);
        gHaveBehind = target && depth && CopyOf(target, gSceneCopy, false) && CopyOf(depth, gDepthCopy, true);
        auto* renderer = RE::BSGraphics::Renderer::GetSingleton();
        gPrepassDepth = renderer ? reinterpret_cast<ID3D11ShaderResourceView*>(renderer->GetDepthStencilData().depthStencils[RE::RENDER_TARGETS_DEPTHSTENCIL::kPOST_ZPREPASS_COPY].depthSRV) : nullptr;
        if (target)
            target->Release();
        if (depth)
            depth->Release();
    }

    void ReplayHeld()
    {
        gPhase = Phase::kNone;
        if (gHeld.empty())
            return;
        TakeBehind();
        static bool logged = false;
        if (!std::exchange(logged, true))
            SKSE::log::info("{} Frozen Lakes passes drawn before the decals, the bed {}", gHeld.size(), gHaveBehind ? "under them" : "not read");
        auto& state = RE::BSGraphics::RendererShadowState::GetSingleton()->GetRuntimeData();
        const auto depthMode = state.depthStencilDepthMode;
        const auto blendMode = state.alphaBlendMode;
        // Opaque as in the pass they left: their depth stands for what draws after them
        state.depthStencilDepthMode = RE::BSGraphics::DepthStencilDepthMode::kTestWrite;
        state.alphaBlendMode = 0;
        state.stateUpdateFlags.set(RE::BSGraphics::DIRTY_DEPTH_MODE, RE::BSGraphics::DIRTY_ALPHA_BLEND);
        gReplaying = true;
        for (const auto& held : gHeld)
            RenderPass::func(held.pass, held.technique, held.alphaTest, held.flags);
        gReplaying = false;
        gHeld.clear();
        state.depthStencilDepthMode = depthMode;
        state.alphaBlendMode = blendMode;
        state.stateUpdateFlags.set(RE::BSGraphics::DIRTY_DEPTH_MODE, RE::BSGraphics::DIRTY_ALPHA_BLEND);
    }

    struct RenderDepth
    {
        static void thunk(bool a_first, bool a_second)
        {
            gPhase = Phase::kDepth;
            func(a_first, a_second);
            gPhase = Phase::kNone;
        }
        static inline REL::Relocation<decltype(thunk)> func;
    };

    struct RenderWorld
    {
        static void thunk(bool a_first)
        {
            gHeld.clear();
            gPhase = Phase::kWorld;
            func(a_first);
            // A held pass is only drawn inside the world's render, at the decals' call: once that render returns its batches may be reused, so
            // a frame that never reached the call (none seen yet) loses its pieces for that frame rather than drawing a pass that may be gone, and
            // the hold ends for good, the pieces drawn where the game draws them, with no bed under them
            if (!gHeld.empty()) {
                SKSE::log::warn("{} Frozen Lakes passes held and the decals' call not reached in the world's render: the pieces are drawn in the game's own pass from now on", gHeld.size());
                gHoldOff = true;
                gHeld.clear();
            }
            gPhase = Phase::kNone;
        }
        static inline REL::Relocation<decltype(thunk)> func;
    };

    // The scene's blended decals, after its opaque pass: the held pieces are drawn just before them, so a decal lands on the ice
    struct BlendedDecals
    {
        static void thunk(RE::BSShaderAccumulator* a_accumulator, std::uint32_t a_flags)
        {
            if (gPhase == Phase::kWorld)
                ReplayHeld();
            func(a_accumulator, a_flags);
        }
        static inline REL::Relocation<decltype(thunk)> func;
    };

    // The calls the pieces' wait goes through (call sites as Open Shaders hooks them); any not as expected leaves the pieces where the game
    // draws them, opaque
    void InstallHold()
    {
        const bool late = REL::Module::IsAtLeast(REL::Version(1, 7, 99, 0));
        const std::uintptr_t main = REL::RelocationID(35560, 36559).address();
        const std::uintptr_t depthCall = main + REL::Relocate<std::uintptr_t>(0x395, late ? 0x3B3 : 0x395);
        const std::uintptr_t worldCall = main + REL::Relocate<std::uintptr_t>(0x831, late ? 0x85E : 0x841);
        const std::uintptr_t passCall = REL::RelocationID(100852, 107642).address() + REL::Relocate<std::uintptr_t>(0x29E, 0x28F);
        const std::uintptr_t decalsCall = REL::RelocationID(99938, 106583).address() + REL::Relocate<std::uintptr_t>(0x319, 0x308);
        const auto isCall = [](std::uintptr_t a_at) { return *reinterpret_cast<const std::uint8_t*>(a_at) == 0xE8; };
        const auto target = [](std::uintptr_t a_at) { return a_at + 5 + *reinterpret_cast<const std::int32_t*>(a_at + 1); };
        const auto startsFunction = [&](std::uintptr_t a_at) {
            DWORD64 imageBase = 0;
            const auto* entry = RtlLookupFunctionEntry(target(a_at), &imageBase, nullptr);
            return entry && imageBase + entry->BeginAddress == target(a_at);
        };
        // The depth and world calls go to the renderer's own Main::RenderDepth and Main::RenderWorld, whose ids are known; the pass and decal calls
        // only to a function's start
        if (!isCall(depthCall) || !isCall(worldCall) || !isCall(passCall) || !isCall(decalsCall) || !startsFunction(passCall) || !startsFunction(decalsCall) ||
            target(depthCall) != REL::RelocationID(100421, 107139).address() || target(worldCall) != REL::RelocationID(100424, 107142).address()) {
            SKSE::log::warn("the game's render calls are not where they were read: Frozen Lakes' ice is drawn without the lake bed under it");
            return;
        }
        static SKSE::Trampoline trampoline{ "FrozenWater" };
        trampoline.create(64);
        RenderDepth::func = trampoline.write_call<5>(depthCall, RenderDepth::thunk);
        RenderWorld::func = trampoline.write_call<5>(worldCall, RenderWorld::thunk);
        RenderPass::func = trampoline.write_call<5>(passCall, RenderPass::thunk);
        BlendedDecals::func = trampoline.write_call<5>(decalsCall, BlendedDecals::thunk);
        SKSE::log::info("Frozen Lakes' ice is drawn over the lake bed under it");
    }

    ID3D11PixelShader* LoadShader(const std::filesystem::path& a_path)
    {
        std::ifstream file(a_path, std::ios::binary);
        const std::vector<char> code{ std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>() };
        ID3D11PixelShader* shader = nullptr;
        if (code.empty() || FAILED(gDevice->CreatePixelShader(code.data(), code.size(), nullptr, &shader)))
            SKSE::log::error("{} is missing or the device refused it", a_path.filename().string());
        return shader;
    }

    bool CreateResources()
    {
        const std::filesystem::path folder = std::filesystem::current_path() / "Data" / "SKSE" / "Plugins" / "FrozenWater";
        constexpr std::array<const char*, 4> shaders{ "IceWater.cso", "IceWater Tex3.cso", "IceWater Tex34.cso", "IceWater Lod.cso" };
        constexpr std::array<const char*, 5> fields{ "cracks.dds", "bubbles.dds", "skin.dds", "floes.dds", "drift.dds" };
        bool ok = true;
        for (std::size_t i = 0; i < shaders.size(); ++i)
            ok &= (gShaders[i] = LoadShader(folder / shaders[i])) != nullptr;
        ok &= (gPieceShaders[0] = LoadShader(folder / "IcePiece.cso")) != nullptr;
        ok &= (gPieceShaders[1] = LoadShader(folder / "IcePiece Spec.cso")) != nullptr;
        ok &= (gShoreShaders[0] = LoadShader(folder / "IceShore.cso")) != nullptr;
        ok &= (gShoreShaders[1] = LoadShader(folder / "IceShore Spec.cso")) != nullptr;
        for (std::size_t i = 0; i < fields.size(); ++i)
            ok &= (gFields[i] = Dds::Load(gDevice, folder / fields[i])) != nullptr;

        const D3D11_SAMPLER_DESC sampler{
            .Filter = D3D11_FILTER_ANISOTROPIC,
            .AddressU = D3D11_TEXTURE_ADDRESS_WRAP,
            .AddressV = D3D11_TEXTURE_ADDRESS_WRAP,
            .AddressW = D3D11_TEXTURE_ADDRESS_WRAP,
            .MipLODBias = 0.0f,
            .MaxAnisotropy = 4,
            .ComparisonFunc = D3D11_COMPARISON_NEVER,
            .BorderColor = {},
            .MinLOD = 0.0f,
            .MaxLOD = D3D11_FLOAT32_MAX
        };
        ok &= SUCCEEDED(gDevice->CreateSamplerState(&sampler, &gSampler));
        const auto buffer = [&](UINT a_size, ID3D11Buffer** a_out) {
            const D3D11_BUFFER_DESC desc{ .ByteWidth = a_size, .Usage = D3D11_USAGE_DYNAMIC, .BindFlags = D3D11_BIND_CONSTANT_BUFFER, .CPUAccessFlags = D3D11_CPU_ACCESS_WRITE, .MiscFlags = 0, .StructureByteStride = 0 };
            return SUCCEEDED(gDevice->CreateBuffer(&desc, nullptr, a_out));
        };
        ok &= buffer(sizeof(Field), &gFieldBuffer) && buffer(sizeof(Field), &gOddBuffer) && buffer(sizeof(Frame), &gFrameBuffer) && buffer(5 * 16, &gPieceBuffer) && buffer(sizeof(Shore), &gShoreBuffer);

        // The water and the collar blend into the colour target only: the game's other targets keep what its own draw wrote
        D3D11_BLEND_DESC blend{};
        blend.IndependentBlendEnable = TRUE;
        blend.RenderTarget[0] = { TRUE, D3D11_BLEND_SRC_ALPHA, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_OP_ADD, D3D11_BLEND_ZERO, D3D11_BLEND_ONE, D3D11_BLEND_OP_ADD, D3D11_COLOR_WRITE_ENABLE_ALL };
        ok &= SUCCEEDED(gDevice->CreateBlendState(&blend, &gBlend));
        blend.RenderTarget[0] = { FALSE, D3D11_BLEND_ONE, D3D11_BLEND_ZERO, D3D11_BLEND_OP_ADD, D3D11_BLEND_ONE, D3D11_BLEND_ZERO, D3D11_BLEND_OP_ADD, D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE };
        // A piece also writes the normal target: its own normal, and no screen-space reflection over the ice's own
        blend.RenderTarget[2] = { FALSE, D3D11_BLEND_ONE, D3D11_BLEND_ZERO, D3D11_BLEND_OP_ADD, D3D11_BLEND_ONE, D3D11_BLEND_ZERO, D3D11_BLEND_OP_ADD, D3D11_COLOR_WRITE_ENABLE_ALL };
        ok &= SUCCEEDED(gDevice->CreateBlendState(&blend, &gOpaque));
        return ok;
    }

    void LoadGroundSnow()
    {
        constexpr const char* path = "textures\\landscape\\snow01.dds";
        RE::BSShaderManager::GetTexture(path, true, gGroundSnow, false);
        if (netimmerse_cast<RE::NiSourceTexture*>(gGroundSnow.get()))
            SKSE::log::info("snow on the ice uses {}", path);
        else {
            gGroundSnow.reset();
            SKSE::log::warn("no landscape snow texture found; snow on the ice keeps its own color");
        }
    }
}


void Ice::SetTint(float a_red, float a_green, float a_blue)
{
    gTint[0].store(a_red, std::memory_order_relaxed);
    gTint[1].store(a_green, std::memory_order_relaxed);
    gTint[2].store(a_blue, std::memory_order_relaxed);
}

void Ice::Install(Host a_host)
{
    gDrawWater = a_host == Host::kStandalone;
    const auto d3d = GetModuleHandleW(L"d3d11.dll");
    gEnb = d3d && GetProcAddress(d3d, "ENBGetSDKVersion");
    if (gEnb)
        SKSE::log::info("ENB is loaded: the ice leaves the sun's shadow to ENB");
    auto* renderer = RE::BSGraphics::Renderer::GetSingleton();
    if (!renderer) {
        SKSE::log::error("no renderer at data load: the ice stays off");
        return;
    }
    gDevice = reinterpret_cast<ID3D11Device*>(renderer->GetRuntimeData().forwarder);
    gContext = reinterpret_cast<ID3D11DeviceContext*>(renderer->GetRuntimeData().context);
    if (!gDevice || !gContext || !CreateResources()) {
        SKSE::log::error("the ice's shaders or textures could not be made: the ice stays off");
        return;
    }
    ReadSettings();
    SortWaters();
    CellWaters::Start();
    LoadGroundSnow();
    const IceMap::Texel open{};
    static_cast<void>(UploadStates({ &open, 1 }, 1));

    REL::Relocation<std::uintptr_t> water{ RE::VTABLE_BSWaterShader[0] };
    SetupTechnique::func = water.write_vfunc(0x2, SetupTechnique::thunk);
    SetupGeometry::func = water.write_vfunc(0x6, SetupGeometry::thunk);
    RestoreGeometry::func = water.write_vfunc(0x7, RestoreGeometry::thunk);
    // A frost spell's floes are hidden while the water's ice draws them: inside Frozen Lakes they stay the game's
    if (gDrawWater) {
        REL::Relocation<std::uintptr_t> hazard{ RE::VTABLE_Hazard[0] };
        HazardLoad3D::func = hazard.write_vfunc(0x6A, HazardLoad3D::thunk);
    }
    REL::Relocation<std::uintptr_t> lighting{ RE::VTABLE_BSLightingShader[0] };
    LightingSetupTechnique::func = lighting.write_vfunc(0x2, LightingSetupTechnique::thunk);
    LightingSetupGeometry::func = lighting.write_vfunc(0x6, LightingSetupGeometry::thunk);
    LightingRestoreGeometry::func = lighting.write_vfunc(0x7, LightingRestoreGeometry::thunk);
    InstallHold();
    gReady = true;
    SKSE::log::info("the ice is drawn {}", gDrawWater ? "over the game's water" : "on Frozen Lakes' pieces only");
}
