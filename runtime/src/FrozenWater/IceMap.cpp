#include "Base.h"

#include "IceMap.h"

#include <numeric>
#include <queue>

namespace
{
    constexpr float kCellSize = 4096.0f;
    constexpr float kHoursBetweenUpdates = 0.25f;
    constexpr float kMonthsBetweenUpdates = 0.02f;
    constexpr float kLongestWeatherHours = 24.0f;
    constexpr float kMostFreshSnow = 0.08f;
    constexpr float kThinnestForSnow = 0.03f;
    constexpr int kOpenSeaReach = 4;
    constexpr float kCurrentWarmth = 2.0f;  // degrees C by which moving water freezes later

    // The month with the days of the month gone as a fraction: Morning Star is 0
    float FractionalMonth(const RE::Calendar& a_calendar)
    {
        constexpr std::array<float, 12> days{ 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
        const std::uint32_t month = std::min(a_calendar.GetMonth(), 11u);
        const float gone = std::max(a_calendar.GetDay() - 1.0f, 0.0f) + a_calendar.GetHour() / 24.0f;
        return static_cast<float>(month) + std::clamp(gone / days[month], 0.0f, 1.0f);
    }
}

bool IceMap::Update(float warmth, const WaterKinds& kinds)
{
    const auto* tes = RE::TES::GetSingleton();
    const auto* calendar = RE::Calendar::GetSingleton();
    if (!tes || !calendar || tes->interiorCell)
        return false;

    bool changed = false;
    const auto* worldSpace = CellWaters::FrozenRoot(tes->GetRuntimeData2().worldSpace);
    if (worldSpace != mapped) {
        Clear();
        mapped = worldSpace;
        waiting = worldSpace != nullptr;
        changed = true;
    }
    // The cells are read once at data load; a game started before that read ends gets its map when it does
    if (waiting) {
        if (const auto* waters = CellWaters::Find(mapped)) {
            waiting = false;
            if (!waters->empty()) {
                MapPlaces(*mapped, *waters, kinds);
                SpreadPlaces();
                changed = true;
            }
        }
    }
    if (places.empty())
        return changed;

    const float hours = calendar->GetHoursPassed();
    const float month = FractionalMonth(*calendar);
    // The date can also be set without any time passing
    if (!changed && warmth == lastWarmth && std::abs(hours - lastHours) < kHoursBetweenUpdates && std::abs(month - lastMonth) < kMonthsBetweenUpdates)
        return false;
    UpdateFreshSnow(hours);
    lastWarmth = warmth;
    lastMonth = month;
    Freeze(month, warmth);
    return true;
}

std::optional<float> IceMap::WaterHeight(std::int32_t a_x, std::int32_t a_y) const
{
    const auto height = heights.find(static_cast<std::int64_t>(a_x) << 32 | static_cast<std::uint32_t>(a_y));
    return height != heights.end() ? std::optional<float>(height->second) : std::nullopt;
}

void IceMap::Clear()
{
    places.clear();
    texels.clear();
    heights.clear();
    size = 0;
    lastHours = -1.0f;
    freshSnow = 0.0f;
}

void IceMap::MapPlaces(const RE::TESWorldSpace& worldSpace, const std::vector<CellWaters::Cell>& waters, const WaterKinds& kinds)
{
    const auto [west, east] = std::ranges::minmax(waters, {}, &CellWaters::Cell::x);
    const auto [south, north] = std::ranges::minmax(waters, {}, &CellWaters::Cell::y);
    const int originX = west.x - 1;
    const int originY = south.y - 1;
    size = static_cast<std::uint32_t>(std::max(east.x - west.x, north.y - south.y) + 3);
    center = { (static_cast<float>(originX) + static_cast<float>(size) * 0.5f) * kCellSize, (static_cast<float>(originY) + static_cast<float>(size) * 0.5f) * kCellSize };
    places.assign(static_cast<std::size_t>(size) * size, {});

    const float seaLevel = worldSpace.defaultWaterHeight;
    std::vector<std::uint8_t> atSeaLevel(places.size());
    std::vector<float> levels(places.size(), std::numeric_limits<float>::quiet_NaN());
    for (const auto& water : waters) {
        const std::size_t index = static_cast<std::size_t>(water.y - originY) * size + static_cast<std::size_t>(water.x - originX);
        const auto kind = kinds.find(water.water);
        places[index] = {
            .temperature = IceClimate::PlaceTemperature(water.height),
            .openSea = 0.0f,
            .kind = kind != kinds.end() ? kind->second : WaterKind{ .freezes = water.water != nullptr, .puddle = false, .current = 0.0f, .marsh = 0.0f },
            .current = 0.0f,
            .known = true
        };
        atSeaLevel[index] = water.height == seaLevel;
        heights[static_cast<std::int64_t>(water.x) << 32 | static_cast<std::uint32_t>(water.y)] = water.height;
        levels[index] = water.height;
    }

    const int width = static_cast<int>(size);
    for (int y = 0; y < width; ++y) {
        for (int x = 0; x < width; ++x) {
            Place& place = places[static_cast<std::size_t>(y) * size + x];
            if (place.kind.current <= 0.0f)
                continue;
            const float level = levels[static_cast<std::size_t>(y) * size + x];
            int same = 0;
            for (int nearY = std::max(y - WaterKind::kWidthReach, 0); nearY <= std::min(y + WaterKind::kWidthReach, width - 1); ++nearY)
                for (int nearX = std::max(x - WaterKind::kWidthReach, 0); nearX <= std::min(x + WaterKind::kWidthReach, width - 1); ++nearX)
                    same += levels[static_cast<std::size_t>(nearY) * size + nearX] == level;
            place.current = WaterKind::CurrentOver(place.kind.current, same);
        }
    }

    // The sea is where nothing but water at sea level lies around: its swell breaks the ice into floes
    for (int y = 0; y < width; ++y) {
        for (int x = 0; x < width; ++x) {
            if (!atSeaLevel[static_cast<std::size_t>(y) * size + x])
                continue;
            const int fromX = std::max(x - kOpenSeaReach, 0), toX = std::min(x + kOpenSeaReach, width - 1);
            const int fromY = std::max(y - kOpenSeaReach, 0), toY = std::min(y + kOpenSeaReach, width - 1);
            int count = 0;
            for (int nearY = fromY; nearY <= toY; ++nearY) {
                const auto row = atSeaLevel.begin() + static_cast<std::ptrdiff_t>(nearY) * width;
                count += std::accumulate(row + fromX, row + toX + 1, 0);
            }
            const int cells = (toX - fromX + 1) * (toY - fromY + 1);
            places[static_cast<std::size_t>(y) * size + x].openSea = IceClimate::Smoothstep(0.75f, 1.0f, static_cast<float>(count) / static_cast<float>(cells));
        }
    }
}

void IceMap::SpreadPlaces()
{
    // Texels are filtered, so a cell without water takes its neighbour's ice
    std::queue<std::uint32_t> next;
    for (std::uint32_t i = 0; i < places.size(); ++i)
        if (places[i].known)
            next.push(i);
    while (!next.empty()) {
        const std::uint32_t from = next.front();
        next.pop();
        const auto spread = [&](bool inside, std::uint32_t to) {
            if (inside && !places[to].known) {
                places[to] = places[from];
                next.push(to);
            }
        };
        const std::uint32_t x = from % size;
        const std::uint32_t y = from / size;
        spread(x > 0, from - 1);
        spread(x + 1 < size, from + 1);
        spread(y > 0, from - size);
        spread(y + 1 < size, from + size);
    }
}

void IceMap::UpdateFreshSnow(float hours)
{
    constexpr float fallPerHour = 0.012f;
    constexpr float settlePerHour = 0.0015f;
    constexpr float rainPerHour = 0.03f;
    const float elapsed = lastHours >= 0.0f ? std::clamp(hours - lastHours, 0.0f, kLongestWeatherHours) : 0.0f;
    lastHours = hours;

    using Flag = RE::TESWeather::WeatherDataFlag;
    const auto* sky = RE::Sky::GetSingleton();
    const auto* weather = sky ? sky->currentWeather : nullptr;
    const bool snowing = weather && weather->data.flags.any(Flag::kSnow);
    const bool raining = weather && !snowing && weather->data.flags.any(Flag::kRainy);
    const float change = snowing ? fallPerHour : raining ? -rainPerHour : -settlePerHour;
    freshSnow = std::clamp(freshSnow + change * elapsed, 0.0f, kMostFreshSnow);
}

void IceMap::Freeze(float month, float warmth)
{
    table.Build(month);
    texels.resize(places.size());
    for (std::size_t i = 0; i < places.size(); ++i) {
        const auto& place = places[i];
        Texel& texel = texels[i];
        texel = { .ice = {}, .floes = 0.0f, .kind = place.kind, .current = place.current };
        if (!place.kind.freezes)
            continue;
        texel.ice = table.At(place.temperature + warmth + kCurrentWarmth * place.current - IceClimate::kSeaFreezingPoint * place.openSea);
        texel.floes = place.openSea;
        if (texel.ice.thickness > kThinnestForSnow && texel.ice.wet == 0.0f)
            texel.ice.snow += freshSnow;
    }
}
