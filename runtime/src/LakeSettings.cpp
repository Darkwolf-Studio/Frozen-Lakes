#include "LakeSettings.h"
#include <RE/Skyrim.h>
#include <Windows.h>
#include <spdlog/spdlog.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <system_error>

namespace lake_settings {
namespace {
    constexpr float vanillaBrightness = 64.0f;
    constexpr float snowrimBrightness = 75.0f;
    struct Appearance {
        float brightness, red{100}, green{100}, blue{100};
    };
    struct Controls {
        Appearance vanilla{vanillaBrightness}, snowrim{snowrimBrightness};
        float freezeTime{100}, thawTime{100};
        int winterStart{12}, springStart{3}; // The INI uses months 1 to 12.
        float danger{100};
    };
    constexpr std::array<int, 4> winterMonths{10,11,12,1}, springMonths{2,3,4,5};
    constexpr auto winterNames = "Frostfall (October)\0Sun's Dusk (November)\0Evening Star (December)\0Morning Star (January)\0";
    constexpr auto springNames = "Sun's Dawn (February)\0First Seed (March)\0Rain's Hand (April)\0Second Seed (May)\0";
    const std::filesystem::path plugins = "Data/SKSE/Plugins";
    bool snowrim{};
    Controls controls;
    std::mutex stateMutex;
    Tuning current;
    std::atomic<std::uint32_t> version{1}, visualVersion{1};
    enum class Status { clean, preview, saved, error };
    Status status = Status::clean;

    float number(const std::filesystem::path& path, const wchar_t* section,
                 const wchar_t* key, float previous, float low, float high) {
        wchar_t value[64]{};
        const auto length=GetPrivateProfileStringW(section,key,L"",value,64,path.c_str());
        if (!length || length>=63) return previous;
        wchar_t* end{};
        const float parsed=std::wcstof(value,&end);
        while (*end==L' ' || *end==L'\t') ++end;
        return end!=value && !*end && std::isfinite(parsed) ? std::clamp(parsed,low,high) : previous;
    }
    void readAppearance(const std::filesystem::path& path,const wchar_t* section,Appearance& a) {
        a.brightness=number(path,section,L"BrightnessPercent",a.brightness,25,150);
        a.red=number(path,section,L"RedPercent",a.red,50,125);
        a.green=number(path,section,L"GreenPercent",a.green,50,125);
        a.blue=number(path,section,L"BluePercent",a.blue,50,125);
    }
    int readMonth(const std::filesystem::path& path,const wchar_t* key,int fallback,const std::array<int,4>& choices) {
        const auto value=number(path,L"Timing",key,static_cast<float>(fallback),1,12);
        const int month=static_cast<int>(value);
        return value==month && std::ranges::find(choices,month)!=choices.end() ? month : fallback;
    }
    void readControls(const std::filesystem::path& path) {
        readAppearance(path,L"VanillaIce",controls.vanilla);
        readAppearance(path,L"SnowrimIce",controls.snowrim);
        controls.freezeTime=number(path,L"Timing",L"FreezeDurationPercent",controls.freezeTime,25,400);
        controls.thawTime=number(path,L"Timing",L"ThawDurationPercent",controls.thawTime,25,400);
        controls.winterStart=readMonth(path,L"WinterStartMonth",controls.winterStart,winterMonths);
        controls.springStart=readMonth(path,L"SpringStartMonth",controls.springStart,springMonths);
        controls.danger=number(path,L"Ice",L"DangerPercent",controls.danger,0,300);
    }
    void publish() {
        const auto& a=snowrim ? controls.snowrim : controls.vanilla;
        const Tuning next{a.brightness/100,a.red/100,a.green/100,a.blue/100,
            100/controls.freezeTime,100/controls.thawTime,controls.winterStart-1,controls.springStart-1,controls.danger/100};
        std::scoped_lock lock(stateMutex);
        const bool visual=next.brightness!=current.brightness || next.red!=current.red ||
            next.green!=current.green || next.blue!=current.blue;
        current=next;
        version.fetch_add(1,std::memory_order_release);
        if (visual) visualVersion.fetch_add(1,std::memory_order_release);
    }
    void writeAppearance(std::ofstream& f,const char* name,const Appearance& a) {
        f<<"["<<name<<"]\nBrightnessPercent="<<a.brightness<<"\nRedPercent="<<a.red
            <<"\nGreenPercent="<<a.green<<"\nBluePercent="<<a.blue<<"\n\n";
    }
    bool saveControls() {
        // Keep menu overrides separate from the packaged defaults and from the user's [Seasons] mode.
        const auto dest=plugins/"FrozenLakes.user.ini";
        const auto tmp=plugins/("FrozenLakes.user."+std::to_string(GetCurrentProcessId())+".tmp");
        std::ofstream f(tmp,std::ios::trunc);
        if (!f) return false;
        writeAppearance(f,"VanillaIce",controls.vanilla);
        writeAppearance(f,"SnowrimIce",controls.snowrim);
        f<<"[Timing]\nFreezeDurationPercent="<<controls.freezeTime<<"\nThawDurationPercent="<<controls.thawTime
            <<"\nWinterStartMonth="<<controls.winterStart<<"\nSpringStartMonth="<<controls.springStart<<"\n";
        f<<"\n[Ice]\nDangerPercent="<<controls.danger<<"\n";
        f.close();
        if (f && MoveFileExW(tmp.c_str(),dest.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) return true;
        std::error_code ignored;
        std::filesystem::remove(tmp,ignored);
        return false;
    }

    struct Vec2 { float x,y; };
    using Draw=void(__stdcall*)();
    struct Menu {
        void (*add)(const char*,Draw){};
        void (*text)(const char*,const char*){};
        bool (*slider)(const char*,float*,float,float,const char*,int){};
        bool (*combo)(const char*,int*,const char*,int){};
        bool (*button)(const char*,Vec2){};
    } menu;
    void footer(bool edited) {
        if (edited) { publish(); status=Status::preview; }
        if (menu.button("Save settings",{})) {
            status=saveControls()?Status::saved:Status::error;
            if (status==Status::saved)
                spdlog::info("Saved {} ice appearance, seasonal timing and ice danger settings",snowrim?"Snowrim":"vanilla");
            else spdlog::warn("Could not save FrozenLakes.user.ini");
        }
        if (status==Status::preview) menu.text("Preview active. Save to keep your settings.",nullptr);
        if (status==Status::saved) menu.text("Settings saved.",nullptr);
        if (status==Status::error) menu.text("Could not save FrozenLakes.user.ini. Your preview is still active.",nullptr);
    }
    void __stdcall appearancePage() {
        auto& a=snowrim ? controls.snowrim : controls.vanilla;
        menu.text(snowrim?"Snowrim ice":"Vanilla ice",nullptr);
        bool edit=menu.slider("Brightness",&a.brightness,25,150,"%.0f%%",0);
        edit|=menu.slider("Red",&a.red,50,125,"%.0f%%",0);
        edit|=menu.slider("Green",&a.green,50,125,"%.0f%%",0);
        edit|=menu.slider("Blue",&a.blue,50,125,"%.0f%%",0);
        if (menu.button("Restore appearance defaults",{})) { a=Appearance{snowrim ? snowrimBrightness : vanillaBrightness}; edit=true; }
        footer(edit);
    }
    bool chooseMonth(const char* label,int& month,const std::array<int,4>& choices,const char* names) {
        int index=static_cast<int>(std::ranges::find(choices,month)-choices.begin());
        if (!menu.combo(label,&index,names,-1) || index<0 || index>=4) return false;
        month=choices[index]; return true;
    }
    void __stdcall seasonsPage() {
        menu.text("Longer durations slow the buildup or retreat of ice.",nullptr);
        bool edit=menu.slider("Freeze duration",&controls.freezeTime,25,400,"%.0f%%",0);
        edit|=menu.slider("Thaw duration",&controls.thawTime,25,400,"%.0f%%",0);
        menu.text("Skyrim calendar dates (Seasons of Skyrim uses its own dates).",nullptr);
        edit|=chooseMonth("Winter starts",controls.winterStart,winterMonths,winterNames);
        edit|=chooseMonth("Spring thaw starts",controls.springStart,springMonths,springNames);
        if (menu.button("Restore timing defaults",{})) {
            controls.freezeTime=controls.thawTime=100; controls.winterStart=12; controls.springStart=3; edit=true;
        }
        footer(edit);
    }
    void __stdcall dangerPage() {
        menu.text("How readily the ice gives way under weight: yours and every other actor's.",nullptr);
        menu.text("Shock still cracks the ice. Fire and strikes can still break it. A horse or a bear is longer than any hole and never breaks it.",nullptr);
        bool edit=menu.slider("Ice danger",&controls.danger,0,300,"%.0f%%",0);
        // A typed value is held to the slider's range, as the INI is.
        controls.danger=std::isfinite(controls.danger) ? std::clamp(controls.danger,0.f,300.f) : 100.f;
        if (menu.button("Restore danger default",{})) { controls.danger=100; edit=true; }
        footer(edit);
    }
    template<class F> bool bind(HMODULE module,const char* name,F& out) {
        out=reinterpret_cast<F>(GetProcAddress(module,name)); return out!=nullptr;
    }
}

void init() {
    if (auto* data=RE::TESDataHandler::GetSingleton())
        snowrim=data->LookupLoadedModByName("SnowrimWinter.esp") || data->LookupLoadedLightModByName("SnowrimWinter.esp");
    readControls(std::filesystem::absolute(plugins/"FrozenLakes.ini"));
    readControls(std::filesystem::absolute(plugins/"FrozenLakes.user.ini"));
    publish();
    spdlog::info("Lake appearance profile={} brightness={:.3f}",snowrim?"Snowrim":"vanilla",snapshot().brightness);
    if (auto module=GetModuleHandleW(L"SKSEMenuFramework.dll")) {
        if (bind(module,"AddSectionItem",menu.add) && bind(module,"igTextUnformatted",menu.text) &&
            bind(module,"igSliderFloat",menu.slider) && bind(module,"igCombo_Str",menu.combo) && bind(module,"igButton",menu.button)) {
            menu.add("Frozen Lakes/Ice appearance",appearancePage);
            menu.add("Frozen Lakes/Freeze and thaw",seasonsPage);
            menu.add("Frozen Lakes/Ice danger",dangerPage);
            spdlog::info("Registered Frozen Lakes appearance, timing and ice danger pages in SKSE Menu Framework");
        } else spdlog::warn("SKSE Menu Framework did not expose the expected widgets; using INI settings");
    }
}
Tuning snapshot() noexcept {
    thread_local std::uint32_t seen{};
    thread_local Tuning cached{};
    const auto revision=version.load(std::memory_order_acquire);
    if (revision!=seen) {
        std::scoped_lock lock(stateMutex);
        cached=current; seen=revision;
    }
    return cached;
}
std::uint32_t appearanceRevision() noexcept { return visualVersion.load(std::memory_order_acquire); }
}
