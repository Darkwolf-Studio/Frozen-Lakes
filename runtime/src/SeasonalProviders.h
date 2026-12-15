#pragma once

#include "LakeClimateInput.h"
#include "LakeSettings.h"
#include <RE/Skyrim.h>
#include <Windows.h>
#include <spdlog/spdlog.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <string>
#include <string_view>

namespace lake_providers
{
    struct Input {
        bool seasonal;
        int season;            // 1 spring, 2 summer, 3 autumn, 4 winter.
        float localBias;       // Positive is colder. Outdoors at the player only.
    };

    namespace detail
    {
        enum class Mode { automatic, calendar, frozen };
        using SeasonFunction = std::uint32_t (*)();
        inline Mode mode = Mode::automatic;
        inline SeasonFunction currentSeason{}, seasonOverride{};
        inline RE::TESGlobal* temperature{};
        inline RE::TESGlobal* frostfallRunning{};
        inline RE::TESGlobal* survivalEnabled{};
        inline RE::TESGlobal* freezingWaterLevel{};
        inline RE::TESQuest* coldQuest{};
        inline int previousSource = -1, previousSeason = -1;
        inline int previousThermometer = -1;

        inline Mode readMode()
        {
            std::ifstream file("Data/SKSE/Plugins/FrozenLakes.ini");
            std::string line;
            bool inSeasons = false;
            while (std::getline(file, line)) {
                if (const auto comment = line.find_first_of(";#"); comment != std::string::npos)
                    line.erase(comment);
                std::erase_if(line, [](char c) { return c == ' ' || c == '\t' || c == '\r'; });
                std::ranges::transform(line, line.begin(), [](char c) {
                    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
                });
                if (line.starts_with('[')) {
                    inSeasons = line == "[seasons]";
                } else if (inSeasons && line.starts_with("mode=")) {
                    const auto name = std::string_view(line).substr(5);
                    if (name == "alwaysfrozen") return Mode::frozen;
                    if (name == "seasonal") return Mode::calendar;
                    if (name != "auto") spdlog::warn("Unknown lake season mode '{}'; using Auto", name);
                    return Mode::automatic;
                }
            }
            return Mode::automatic;
        }

        inline int calendarSeason()
        {
            const auto* calendar = RE::Calendar::GetSingleton();
            // Last Seed is vanilla's new-game month before a calendar is restored.
            const float month = calendar && calendar->gameMonth ? calendar->gameMonth->value : 7.0f;
            const auto settings=lake_settings::snapshot();
            return climate::calendarSeason(month,settings.winterMonth,settings.springMonth);
        }

        inline bool readColdProperty(RE::BSScript::IVirtualMachine& vm,
            const RE::BSTSmartPointer<RE::BSScript::Object>& script,
            const RE::BSFixedString& name, RE::BSScript::Variable& value)
        {
            // The observation belongs to Survival_NeedCold, but its update state belongs to Survival_NeedBase.
            for (auto* type = script->GetTypeInfo(); type; type = type->GetParent()) {
                const auto index = type->GetPropertyIndex(name);
                if (index != UINT32_MAX) return vm.GetVariableValue(script, index, value);
            }
            return false;
        }

        inline std::optional<float> survivalReading(double gameHour)
        {
            if (!survivalEnabled || survivalEnabled->value != 1.0f || !coldQuest || !freezingWaterLevel ||
                !coldQuest->IsEnabled() || !coldQuest->IsRunning())
                return std::nullopt;
            const auto* player = RE::PlayerCharacter::GetSingleton();
            if (!player || player->AsActorState()->IsSwimming()) return std::nullopt;

            RE::BSScript::IVirtualMachine* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
            auto* handles = vm ? vm->GetObjectHandlePolicy() : nullptr;
            if (!handles) return std::nullopt;
            const auto handle = handles->GetHandleForObject(RE::FormType::Quest, coldQuest);
            RE::BSTSmartPointer<RE::BSScript::Object> script;
            if (!vm->FindBoundObject(handle, "Survival_NeedCold", script) || !script) return std::nullopt;

            // Read the quest's last outdoor observation without running any Survival scripts.
            RE::BSScript::Variable first, updated, level;
            if (!readColdProperty(*vm, script, "firstUpdate", first) || !first.IsBool() || first.GetBool() ||
                !readColdProperty(*vm, script, "lastTimeInGameHours", updated) || !updated.IsFloat() ||
                !readColdProperty(*vm, script, "currentColdLevel", level) || !level.IsInt())
                return std::nullopt;
            return climate::survivalBias(level.GetSInt(), freezingWaterLevel->value, updated.GetFloat(), gameHour);
        }
    }

    inline void init()
    {
        using namespace detail;
        mode = readMode();
        // SKSE has loaded its plugins before DataLoaded. Only inspect an existing module.
        if (const auto module = GetModuleHandleW(L"po3_SeasonsOfSkyrim.dll")) {
            currentSeason = reinterpret_cast<SeasonFunction>(GetProcAddress(module, "GetCurrentSeason"));
            seasonOverride = reinterpret_cast<SeasonFunction>(GetProcAddress(module, "GetSeasonOverride"));
        }
        if (auto* data = RE::TESDataHandler::GetSingleton()) {
            constexpr auto survival = "ccQDRSSE001-SurvivalMode.esl";
            survivalEnabled = data->LookupForm<RE::TESGlobal>(0x826, survival);
            freezingWaterLevel = data->LookupForm<RE::TESGlobal>(0x815, survival);
            coldQuest = data->LookupForm<RE::TESQuest>(0x896, survival);
            // Verified against Chesko's Frostfall.esp and FrostUtil.GetCurrentTemperature().
            frostfallRunning = data->LookupForm<RE::TESGlobal>(0x06DCFB, "Frostfall.esp");
            temperature = data->LookupForm<RE::TESGlobal>(0x0665F9, "Frostfall.esp");
            if (frostfallRunning && !temperature) {
                // Frostfall's public read-only mirror is injected into its Update.esm master.
                temperature = data->LookupForm<RE::TESGlobal>(0xCC0E07, "Update.esm");
            }
        }
        spdlog::info("Lake climate mode={}, Seasons of Skyrim API={}, Frostfall temperature/status globals={}/{}",
            mode == Mode::automatic ? "Auto" : mode == Mode::calendar ? "Seasonal" : "AlwaysFrozen",
            currentSeason != nullptr, temperature != nullptr, frostfallRunning != nullptr);
    }

    inline Input sample(bool outdoors, double gameHour)
    {
        using namespace detail;
        if (mode == Mode::frozen) return { false, 4, 0.0f };

        int season = 0;
        if (mode == Mode::automatic && currentSeason) {
            if (seasonOverride) season = climate::fromSeasonsAPI(seasonOverride());
            if (!season) season = climate::fromSeasonsAPI(currentSeason());
        }
        const int source = season ? 1 : 0;
        if (!season) season = calendarSeason();

        // Frostfall's own start/stop scripts set 2 for running and 1 for stopped.
        // The readings are local climate temperature, independent of player exposure and gear.
        const auto survival = outdoors ? survivalReading(gameHour) : std::nullopt;
        const bool frostfall = outdoors && frostfallRunning && frostfallRunning->value == 2.0f &&
            temperature && std::isfinite(temperature->value);
        const float bias = survival.value_or(frostfall ? climate::frostfallBias(temperature->value) : 0.0f);
        const int thermometer = survival ? 2 : frostfall ? 1 : 0;
        if (source != previousSource || season != previousSeason || thermometer != previousThermometer) {
            spdlog::info("Lake season input: {} season={} outdoor reading={} local bias={:.3f}",
                source ? "Seasons of Skyrim" : "Skyrim calendar", season,
                survival ? "Survival Mode" : frostfall ? "Frostfall" : "none", bias);
            previousSource = source;
            previousSeason = season;
            previousThermometer = thermometer;
        }
        return { true, season, bias };
    }
}
