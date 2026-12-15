#include <RE/Skyrim.h>
#include <RE/B/BSResourceNiBinaryStream.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <spdlog/spdlog.h>
#include <chrono>
#include <future>
#include "LakeAlbedo.h"
#include "LakeAppearance.h"
#include "LakeSettings.h"

namespace lake_appearance {
namespace {
using Microsoft::WRL::ComPtr;
using Clock=std::chrono::steady_clock;
constexpr auto path="textures\\Snowrim\\Lakes\\ice_clear_d.dds";
struct Variant {
    ComPtr<ID3D11Texture2D> texture;
    lake_albedo::Image image;
};
struct Source {
    RE::NiPointer<RE::NiSourceTexture> owner;
    ComPtr<ID3D11ShaderResourceView> original,installed;
    ID3D11Texture2D* applied{};
};
std::vector<Source> sources;
std::future<Variant> outstanding;
Variant current;
std::uint32_t requested{},working{};
bool initialized=false,queued=false,needsBind=false;
bool sawSurface=false,lookup=false;
Clock::time_point after,nextScan,nextLookup;
lake_albedo::RGB color;

Variant generate(ComPtr<ID3D11Device> device,lake_albedo::RGB gains) {
    RE::BSResourceNiBinaryStream stream(path);
    std::array<std::uint8_t,148> header;
    if(!stream.good() || !stream.read(header.data(),static_cast<unsigned>(header.size()))) return {};
    const auto image=lake_albedo::header(header);
    if(!image.bytes) return {};
    std::vector<std::uint8_t> data(image.bytes);
    if(!stream.read(data.data(),static_cast<unsigned>(data.size()))) return {};
    lake_albedo::Table table(gains);
    for(std::size_t i=0;i<data.size();i+=16) table.transform(data.data()+i);
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width=image.width; desc.Height=image.height; desc.MipLevels=image.mips; desc.ArraySize=1;
    desc.Format=DXGI_FORMAT_BC7_TYPELESS; desc.SampleDesc.Count=1;
    desc.Usage=D3D11_USAGE_IMMUTABLE; desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    std::array<D3D11_SUBRESOURCE_DATA,16> sub{};
    std::size_t cursor=0;
    for(unsigned i=0;i<image.mips;++i) {
        const unsigned w=std::max(1u,image.width>>i),h=std::max(1u,image.height>>i);
        const unsigned pitch=((w+3)/4)*16, size=pitch*((h+3)/4);
        sub[i]={data.data()+cursor,pitch,size};
        cursor+=size;
    }
    Variant result{{},image};
    if(FAILED(device->CreateTexture2D(&desc,sub.data(),&result.texture))) return {};
    return result;
}
struct Job {
    std::packaged_task<Variant()> run;
    HMODULE module{};
};
void CALLBACK onWorker(PTP_CALLBACK_INSTANCE instance,void* context) {
    std::unique_ptr<Job> job(static_cast<Job*>(context));
    FreeLibraryWhenCallbackReturns(instance,job->module);
    job->run();
}
bool start(ID3D11Device* device) {
    auto job=std::make_unique<Job>();
    job->run=std::packaged_task<Variant()>([dev=ComPtr<ID3D11Device>(device),g=color]{return generate(dev,g);});
    auto future=job->run.get_future();
    if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,reinterpret_cast<LPCWSTR>(&onWorker),&job->module)) return false;
    if(!TrySubmitThreadpoolCallback(onWorker,job.get(),nullptr)) { FreeLibrary(job->module); return false; }
    job.release();
    outstanding=std::move(future);
    working=requested;
    return true;
}
// All scene/material registration runs on the game thread. The engine owns
// its NiSourceTexture and one reference to the active view. Keep its original
// view alive and exchange only that owned COM reference while the renderer is
// locked. The original compressed texture, geometry and shader state are intact.
bool bind(Source& source,const Variant& variant) {
    auto* rd=source.owner->rendererTexture;
    if(!rd || !rd->resourceView) return false;
    if(source.installed && rd->resourceView!=source.installed.Get()) {
        source.installed.Reset(); source.original.Reset(); source.applied=nullptr; // Engine reloaded the texture.
    }
    if(source.installed && source.applied==variant.texture.Get()) return true;
    if(!variant.texture && !source.installed) return true;
    if(!source.original) source.original=rd->resourceView;
    ComPtr<ID3D11ShaderResourceView> replacement;
    if(variant.texture) {
        D3D11_SHADER_RESOURCE_VIEW_DESC view{};
        source.original->GetDesc(&view);
        if(view.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D ||
            (view.Format!=DXGI_FORMAT_BC7_UNORM && view.Format!=DXGI_FORMAT_BC7_UNORM_SRGB)) return true;
        ComPtr<ID3D11Resource> base;
        ComPtr<ID3D11Texture2D> originalTexture;
        source.original->GetResource(&base);
        if(FAILED(base.As(&originalTexture))) return true;
        D3D11_TEXTURE2D_DESC originalDesc{};
        originalTexture->GetDesc(&originalDesc);
        unsigned skip=0;
        while(skip+1<variant.image.mips && std::max(1u,variant.image.width>>skip)>originalDesc.Width) ++skip;
        if(std::max(1u,variant.image.width>>skip)!=originalDesc.Width ||
           std::max(1u,variant.image.height>>skip)!=originalDesc.Height) return true;
        view.Texture2D.MostDetailedMip+=skip;
        if(view.Texture2D.MostDetailedMip>=variant.image.mips) return true;
        view.Texture2D.MipLevels=std::min(view.Texture2D.MipLevels,variant.image.mips-view.Texture2D.MostDetailedMip);
        ComPtr<ID3D11Device> device;
        variant.texture->GetDevice(&device);
        ComPtr<ID3D11Device> originalDevice;
        originalTexture->GetDevice(&originalDevice);
        if(device.Get()!=originalDevice.Get()) {
            if(!outstanding.valid()) { queued=true; after=Clock::now(); }
            return true;
        }
        if(FAILED(device->CreateShaderResourceView(variant.texture.Get(),&view,&replacement))) return true;
    } else replacement=source.original;
    replacement->AddRef();  // The renderer owns this reference.
    std::exchange(rd->resourceView,replacement.Get())->Release();
    source.installed=variant.texture ? replacement : nullptr;
    source.applied=variant.texture.Get();
    if(!variant.texture) source.original.Reset();
    return true;
}
bool matches(const char* name) {
    if(!name) return false;
    const auto equal=[](std::string_view a,std::string_view b) {
        return a.size()==b.size() && std::equal(a.begin(),a.end(),b.begin(),[](char x,char y){
            if(x=='/') x='\\';
            if(x>='A' && x<='Z') x=static_cast<char>(x+('a'-'A'));
            return x==y;
        });
    };
    const std::string_view s(name);
    return equal(s,"textures\\snowrim\\lakes\\ice_clear_d.dds") || equal(s,"snowrim\\lakes\\ice_clear_d.dds");
}
void registerSource(RE::NiSourceTexture* texture) {
    if(!texture || std::ranges::any_of(sources,[&](const Source& s){return s.owner.get()==texture;})) return;
    auto& entry=sources.emplace_back();
    entry.owner.reset(texture);
    needsBind=true;
    if(current.texture) {
        auto* renderer=RE::BSGraphics::Renderer::GetSingleton();
        auto* lock=renderer ? reinterpret_cast<CRITICAL_SECTION*>(&renderer->GetLock()) : nullptr;
        if(lock && TryEnterCriticalSection(lock)) {
            bind(entry,current);
            LeaveCriticalSection(lock);
        }
    }
}
}
void observe(RE::BSGeometry* geometry) {
    sawSurface=true;
    if(lake_albedo::identity(color)) return;
    auto* property=geometry ? geometry->lightingShaderProp_cast() : nullptr;
    auto* material=property ? static_cast<RE::BSLightingShaderMaterialBase*>(property->material) : nullptr;
    auto* texture=material ? material->diffuseTexture.get() : nullptr;
    if(texture && matches(texture->name.c_str())) registerSource(texture);
    else lookup=true; // A template can first reach the scene before its diffuse is resident.
}
void update() {
    const auto revision=lake_settings::appearanceRevision();
    const auto now=Clock::now();
    if(!initialized || revision!=requested) {
        const auto settings=lake_settings::snapshot();
        color={settings.brightness*settings.red,settings.brightness*settings.green,settings.brightness*settings.blue};
        requested=revision;
        after=initialized ? now+std::chrono::milliseconds(250) : now;
        initialized=true;
        queued=!lake_albedo::identity(color);
        lookup=queued && sawSurface;
        if(!queued) { current={}; needsBind=true; }
    }
    if(outstanding.valid() && outstanding.wait_for(std::chrono::seconds(0))==std::future_status::ready) {
        try {
            auto done=outstanding.get();
            if(working==requested && !lake_albedo::identity(color)) {
                if(done.texture) { current=std::move(done); needsBind=true; }
                else spdlog::warn("Lake albedo variant unavailable; keeping current diffuse.");
            }
        } catch(const std::exception& e) { spdlog::warn("Lake albedo worker: {}",e.what()); }
    }
    auto* renderer=RE::BSGraphics::Renderer::GetSingleton();
    if(!renderer) return;
    if(queued && !outstanding.valid() && now>=after) {
        auto* device=reinterpret_cast<ID3D11Device*>(RE::BSGraphics::Renderer::GetDevice());
        if(device) {
            queued=false;
            if(!start(device)) spdlog::warn("Unable to queue the lake diffuse worker; keeping current diffuse.");
        }
    }
    if(lookup && now>=nextLookup) {
        nextLookup=now+std::chrono::seconds(3);
        RE::NiPointer<RE::NiTexture> canonical;
        // Ask for the exact resource by path. An unnamed texture sitting on a
        // material may merely be an engine-wide fallback and is never adopted.
        RE::BSShaderManager::GetTexture(path,false,canonical,false);
        auto* source=canonical ? netimmerse_cast<RE::NiSourceTexture*>(canonical.get()) : nullptr;
        if(source && (source->name.empty() || matches(source->name.c_str())) && source->rendererTexture &&
            source->rendererTexture->resourceView) {
            D3D11_SHADER_RESOURCE_VIEW_DESC desc{};
            source->rendererTexture->resourceView->GetDesc(&desc);
            if(desc.ViewDimension==D3D11_SRV_DIMENSION_TEXTURE2D &&
                (desc.Format==DXGI_FORMAT_BC7_UNORM_SRGB || desc.Format==DXGI_FORMAT_BC7_UNORM) &&
                source->rendererTexture->width>=128 && source->rendererTexture->height>=128) {
                registerSource(source);
                lookup=false;
            }
        }
    }
    if(needsBind || (!sources.empty() && now>=nextScan)) {
        auto* lock=reinterpret_cast<CRITICAL_SECTION*>(&renderer->GetLock());
        if(TryEnterCriticalSection(lock)) {
            needsBind=false;
            nextScan=now+std::chrono::seconds(2);
            std::erase_if(sources,[&](Source& s){
                if(lake_albedo::identity(color) || s.owner->GetRefCount()==1) {
                    bind(s,{});
                    return true;
                }
                if(!bind(s,current)) needsBind=true;
                return false;
            });
            LeaveCriticalSection(lock);
        }
    }
}
}
