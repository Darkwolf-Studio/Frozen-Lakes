#include "Base.h"

#include "CellWaters.h"

#include "EspCells.h"

#include <fstream>
#include <functional>
#include <limits>
#include <thread>

namespace
{
    constexpr RE::FormID kSkyrimClimate = 0x00000812;
    constexpr float kCellSize = 4096.0f;
    constexpr std::int32_t kMostCells = 256;  // along each side; Tamriel spans under 200

    // A slot for each worldspace, all set before the reading thread starts so the list never changes size under a reader; the thread fills
    // them in this order and `gDone` says how many are whole
    std::vector<std::pair<const RE::TESWorldSpace*, std::vector<CellWaters::Cell>>> gRead;
    std::atomic<std::size_t> gDone{ 0 };

    // Every exterior cell of each worldspace in every loaded plugin, read off the files themselves on this thread: the game's own file objects
    // are left to its loaders, which read them while a save loads beside this. Every plugin in load order, not only a worldspace's own source
    // files, so a plugin that changes a cell's water and not the worldspace record still wins; each file is opened once for all the
    // worldspaces, and one without them is passed over after its top groups' headers
    std::vector<EspCells::Cells> ReadFiles(const std::vector<RE::TESWorldSpace*>& a_roots, const std::vector<RE::TESFile*>& a_files, const std::filesystem::path& a_data)
    {
        std::vector<EspCells::Cells> found(a_roots.size());
        for (auto* file : a_files) {
            std::ifstream stream(a_data / std::filesystem::path(std::string(file->GetFilename())), std::ios::binary);
            if (!stream) {
                SKSE::log::warn("{} could not be opened for the cells' water", file->GetFilename());
                continue;
            }
            const std::function<std::uint32_t(std::uint32_t)> runtime = [file](std::uint32_t a_id) { return file->GetRuntimeFormID(a_id); };
            for (std::size_t i = 0; i < a_roots.size(); ++i) {
                if (!EspCells::ReadWorld(stream, a_roots[i]->GetFormID(), runtime, found[i])) {
                    SKSE::log::warn("{} could not be read for the cells' water", file->GetFilename());
                    break;
                }
            }
        }
        return found;
    }

    // The cells of one worldspace with water to see, inside its own bounds
    std::vector<CellWaters::Cell> Cells(const RE::TESWorldSpace* a_worldSpace, const EspCells::Cells& a_found)
    {
        std::vector<CellWaters::Cell> cells;
        const float defaultHeight = a_worldSpace->defaultWaterHeight;
        // A plugin may name any grid; the map spans only the worldspace's own bounds
        const auto toCell = [](float a_units) { return static_cast<std::int32_t>(std::floor(a_units / kCellSize)); };
        const std::int32_t minX = toCell(a_worldSpace->minimumCoords.x), minY = toCell(a_worldSpace->minimumCoords.y);
        const std::int32_t maxX = std::min(toCell(a_worldSpace->maximumCoords.x), minX + kMostCells);
        const std::int32_t maxY = std::min(toCell(a_worldSpace->maximumCoords.y), minY + kMostCells);
        for (const auto& [key, cell] : a_found) {
            const auto x = static_cast<std::int32_t>(key >> 32), y = static_cast<std::int32_t>(static_cast<std::uint32_t>(key));
            if (x < minX || x > maxX || y < minY || y > maxY)
                continue;
            // As the game reads it: from 2147483600 up (the largest float, written for most cells) the cell keeps its worldspace's default
            // water; a cell whose water lies below all its land has none to see, nor one its winning record says has no water
            float height = cell.height.value_or(defaultHeight);
            if (height >= 2147483600.0f)
                height = defaultHeight;
            if (!cell.hasCell || !cell.hasWater || !cell.lowestLand || !std::isfinite(height) || height <= *cell.lowestLand)
                continue;
            auto* water = cell.water ? RE::TESForm::LookupByID<RE::TESWaterForm>(cell.water) : nullptr;
            cells.push_back({ x, y, height, water ? water : a_worldSpace->worldWater });
        }
        return cells;
    }
}

const RE::TESWorldSpace* CellWaters::FrozenRoot(const RE::TESWorldSpace* a_worldSpace)
{
    using Use = RE::TESWorldSpace::ParentUseFlag;
    const auto* land = a_worldSpace;
    while (land && land->parentWorld && land->parentUseFlags.any(Use::kUseLandData))
        land = land->parentWorld;
    const auto* climate = a_worldSpace;
    while (climate && climate->parentWorld && climate->parentUseFlags.any(Use::kUseClimateData))
        climate = climate->parentWorld;
    return land && climate && climate->climate && climate->climate->GetFormID() == kSkyrimClimate ? land : nullptr;
}

void CellWaters::Start()
{
    auto* data = RE::TESDataHandler::GetSingleton();
    if (!data)
        return;
    std::vector<RE::TESWorldSpace*> roots;
    for (auto* worldSpace : data->GetFormArray<RE::TESWorldSpace>()) {
        auto* root = const_cast<RE::TESWorldSpace*>(FrozenRoot(worldSpace));
        if (root && std::ranges::find(roots, root) == roots.end())
            roots.push_back(root);
    }
    gRead.clear();
    for (auto* root : roots)
        gRead.emplace_back(root, std::vector<CellWaters::Cell>{});
    // The loaded plugins in load order, taken here on the main thread: a later one's cell wins
    std::vector<RE::TESFile*> files;
    for (auto* file : data->files)
        if (file && file->compileIndex != 0xFF)
            files.push_back(file);
    const auto dataFolder = std::filesystem::current_path() / "Data";
    std::thread([roots, files, dataFolder]() {
        const auto start = std::chrono::steady_clock::now();
        const auto found = ReadFiles(roots, files, dataFolder);
        const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
        SKSE::log::info("{} plugins read for the cells' water of {} worldspaces in {} ms", files.size(), roots.size(), took);
        for (std::size_t i = 0; i < roots.size(); ++i) {
            gRead[i].second = Cells(roots[i], found[i]);
            gDone.store(i + 1, std::memory_order_release);
            SKSE::log::info("{}: {} cells with water", roots[i]->GetFormEditorID(), gRead[i].second.size());
        }
    }).detach();
}

const std::vector<CellWaters::Cell>* CellWaters::Find(const RE::TESWorldSpace* a_root)
{
    const std::size_t done = gDone.load(std::memory_order_acquire);
    for (std::size_t i = 0; i < done; ++i)
        if (gRead[i].first == a_root)
            return &gRead[i].second;
    return nullptr;
}
