#include "Base.h"

#include "Ice.h"

#include "Dds.h"
#include "IceMap.h"
#include "WaterTechnique.h"

#include <fstream>

namespace
{
    // Must match IcePiece.hlsl and FrozenWater/WaterIce.hlsli
    constexpr UINT kFirstTextureSlot = 80;
    constexpr UINT kSamplerSlot = 15;
    constexpr UINT kFieldSlot = 9;
    constexpr UINT kFrameSlot = 13;
    constexpr UINT kPieceSlot = 10;
    constexpr UINT kViews = 7;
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
        std::array<std::array<float, 4>, kMaxSpellIce> spellIce{};  // middle and radius; WaterIce.hlsli's layout, none drawn here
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

    ID3D11Device* gDevice = nullptr;
    ID3D11DeviceContext* gContext = nullptr;
    std::array<ID3D11PixelShader*, 2> gPieceShaders{};
    std::array<ID3D11ShaderResourceView*, 5> gFields{};
    ID3D11Texture2D* gState = nullptr;
    ID3D11ShaderResourceView* gStateView = nullptr;
    std::uint32_t gStateSize = 0;
    ID3D11SamplerState* gSampler = nullptr;
    ID3D11Buffer* gFieldBuffer = nullptr;
    ID3D11Buffer* gFrameBuffer = nullptr;
    ID3D11Buffer* gPieceBuffer = nullptr;
    ID3D11BlendState* gOpaque = nullptr;
    std::unordered_map<ID3D11DepthStencilState*, ID3D11DepthStencilState*> gDepthStates;
    RE::NiPointer<RE::NiTexture> gGroundSnow;

    bool gReady = false;
    bool gStateChanged = true;
    bool gInterior = false;
    std::uint64_t gLastFrame = 0;
    std::uint32_t gLightingDescriptor = 0;
    const RE::BSRenderPass* gPiecePass = nullptr;
    bool gPieceSpecular = false;
    bool gPieceAlphaTest = false;
    bool gPieceShadow = false;
    // ENB draws the sun's shadow itself and leaves its own data where the game's shadow mask stands: read there, it flecks the ice
    bool gEnb = false;
    bool gPieceSeen = false;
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

    // Once a frame, at the first water drawn: the map and the light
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
        UpdateLight();
        if (!std::exchange(gStateChanged, false))
            return;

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
        std::array<ID3D11ShaderResourceView*, kViews> views{};
        ID3D11SamplerState* sampler = nullptr;
        std::array<ID3D11Buffer*, 3> buffers{};  // b9, b10, b13
        ID3D11BlendState* blend = nullptr;
        std::array<float, 4> factor{};
        UINT mask = 0;
        ID3D11DepthStencilState* depth = nullptr;
        UINT stencil = 0;

        Bindings()
        {
            gContext->PSGetShader(&shader, instances.data(), &instanceCount);
            instanceCount = std::min<UINT>(instanceCount, D3D11_SHADER_MAX_INTERFACES);
            gContext->PSGetShaderResources(kFirstTextureSlot, kViews, views.data());
            gContext->PSGetSamplers(kSamplerSlot, 1, &sampler);
            gContext->PSGetConstantBuffers(kFieldSlot, 1, &buffers[0]);
            gContext->PSGetConstantBuffers(kPieceSlot, 1, &buffers[1]);
            gContext->PSGetConstantBuffers(kFrameSlot, 1, &buffers[2]);
            gContext->OMGetBlendState(&blend, factor.data(), &mask);
            gContext->OMGetDepthStencilState(&depth, &stencil);
        }

        ~Bindings()
        {
            gContext->PSSetShader(shader, instanceCount ? instances.data() : nullptr, instanceCount);
            gContext->PSSetShaderResources(kFirstTextureSlot, kViews, views.data());
            gContext->PSSetSamplers(kSamplerSlot, 1, &sampler);
            gContext->PSSetConstantBuffers(kFieldSlot, 1, &buffers[0]);
            gContext->PSSetConstantBuffers(kPieceSlot, 1, &buffers[1]);
            gContext->PSSetConstantBuffers(kFrameSlot, 1, &buffers[2]);
            gContext->OMSetBlendState(blend, factor.data(), mask);
            gContext->OMSetDepthStencilState(depth, stencil);
            for (IUnknown* held : std::initializer_list<IUnknown*>{ shader, sampler, buffers[0], buffers[1], buffers[2], blend, depth })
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
    void BindIce(ID3D11PixelShader* a_shader, ID3D11Buffer* a_field, ID3D11ShaderResourceView* a_state)
    {
        const std::array<ID3D11ShaderResourceView*, kViews> views{ gFields[0], gFields[1], gFields[2], gFields[3], a_state, gFields[4], GroundSnowView() };
        gContext->PSSetShader(a_shader, nullptr, 0);
        gContext->PSSetShaderResources(kFirstTextureSlot, kViews, views.data());
        gContext->PSSetSamplers(kSamplerSlot, 1, &gSampler);
        gContext->PSSetConstantBuffers(kFieldSlot, 1, &a_field);
        gContext->PSSetConstantBuffers(kPieceSlot, 1, &gPieceBuffer);
        gContext->PSSetConstantBuffers(kFrameSlot, 1, &gFrameBuffer);
    }

    // The shape just drawn, drawn once more with the game's vertex shader and buffers still bound and our pixel shader
    void Redraw(const RE::BSRenderPass* a_pass, ID3D11PixelShader* a_shader, ID3D11Buffer* a_field, ID3D11ShaderResourceView* a_state, ID3D11BlendState* a_blend)
    {
        auto* shape = a_pass->geometry ? a_pass->geometry->AsTriShape() : nullptr;
        // Redrawn whole from its first index, so never a shape the game draws in parts: a body's segments or distant land's cells
        if (netimmerse_cast<RE::BSSubIndexTriShape*>(shape) || netimmerse_cast<RE::BSMultiIndexTriShape*>(shape))
            return;
        const std::uint32_t indices = shape ? shape->GetTrishapeRuntimeData().triangleCount * 3u : 0u;
        if (!indices || !a_shader)
            return;
        const Bindings saved;
        BindIce(a_shader, a_field, a_state);
        gContext->OMSetBlendState(a_blend, nullptr, 0xFFFFFFFF);
        gContext->OMSetDepthStencilState(TestOnly(saved.depth), saved.stencil);
        gContext->DrawIndexed(indices, 0, 0);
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
        gFrame.inputs = (gPieceAlphaTest ? WaterTechnique::kAlphaTest : 0) | (gPieceShadow ? WaterTechnique::kShadowMask : 0);
        return UploadFrame();
    }

    void DrawPiece(const RE::BSRenderPass* a_pass)
    {
        if (PreparePiece(a_pass))
            Redraw(a_pass, gPieceShaders[gPieceSpecular ? 1 : 0], gFieldBuffer, gStateView, gOpaque);
    }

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
            constexpr std::uint32_t specular = 0x200, rimLighting = 0x800, ambientSpecular = 0x20000;
            const bool specularOut = (gLightingDescriptor & (specular | rimLighting | ambientSpecular)) != 0;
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
            // Drawn again over the game's own draw, at its RestoreGeometry
            gPiecePass = a_pass;
            if (!std::exchange(gPieceSeen, true))
                SKSE::log::info("Frozen Lakes' ice is drawn as this ice (descriptor {:08X})", gLightingDescriptor);
        }
        static inline REL::Relocation<decltype(thunk)> func;
    };

    struct LightingRestoreGeometry
    {
        static void thunk(RE::BSShader* a_shader, RE::BSRenderPass* a_pass, std::uint32_t a_flags)
        {
            if (gPiecePass && gPiecePass == a_pass)
                DrawPiece(a_pass);
            gPiecePass = nullptr;
            func(a_shader, a_pass, a_flags);
        }
        static inline REL::Relocation<decltype(thunk)> func;
    };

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
        constexpr std::array<const char*, 5> fields{ "cracks.dds", "bubbles.dds", "skin.dds", "floes.dds", "drift.dds" };
        bool ok = true;
        ok &= (gPieceShaders[0] = LoadShader(folder / "IcePiece.cso")) != nullptr;
        ok &= (gPieceShaders[1] = LoadShader(folder / "IcePiece Spec.cso")) != nullptr;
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
        ok &= buffer(sizeof(Field), &gFieldBuffer) && buffer(sizeof(Frame), &gFrameBuffer) && buffer(5 * 16, &gPieceBuffer);

        // A piece writes the colour target, not its alpha; the game's other targets keep what its own draw wrote
        D3D11_BLEND_DESC blend{};
        blend.IndependentBlendEnable = TRUE;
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

void Ice::Install()
{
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

    REL::Relocation<std::uintptr_t> lighting{ RE::VTABLE_BSLightingShader[0] };
    LightingSetupTechnique::func = lighting.write_vfunc(0x2, LightingSetupTechnique::thunk);
    LightingSetupGeometry::func = lighting.write_vfunc(0x6, LightingSetupGeometry::thunk);
    LightingRestoreGeometry::func = lighting.write_vfunc(0x7, LightingRestoreGeometry::thunk);
    gReady = true;
    SKSE::log::info("the ice is drawn on Frozen Lakes' pieces");
}
