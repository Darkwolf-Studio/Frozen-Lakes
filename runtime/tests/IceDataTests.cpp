// The ice's data, off the game: the kind of a water from its record, the ice a place carries by date, and the cells' water read
// straight off a plugin file (src/FrozenWater/WaterKind.h, IceClimate.h, Inflate.h, EspCells.h)
#include "FrozenWater/EspCells.h"
#include "FrozenWater/IceClimate.h"
#include "FrozenWater/Inflate.h"
#include "FrozenWater/WaterKind.h"
#include <cmath>
#include <cstdio>
#include <sstream>
#include <string>
#define CHECK(expr) do { if(!(expr)) { std::fprintf(stderr,"ice data check failed on line %d: %s\n",__LINE__,#expr); return 1; } } while(false)

namespace {
    bool within(float a, float b, float margin) { return std::abs(a - b) <= margin; }

    void put32(std::string& out, std::uint32_t value) { out.append(reinterpret_cast<const char*>(&value), 4); }
    void putTag(std::string& out, const char (&tag)[5]) { out.append(tag, 4); }
    std::string field(const char (&tag)[5], const std::string& bytes) {
        std::string out;
        putTag(out, tag);
        const auto size = static_cast<std::uint16_t>(bytes.size());
        out.append(reinterpret_cast<const char*>(&size), 2);
        return out + bytes;
    }
    template <class T> std::string raw(const T& value) { return std::string(reinterpret_cast<const char*>(&value), sizeof(T)); }
    std::string record(const char (&tag)[5], std::uint32_t flags, std::uint32_t form, const std::string& data) {
        std::string out;
        putTag(out, tag);
        put32(out, static_cast<std::uint32_t>(data.size()));
        put32(out, flags);
        put32(out, form);
        put32(out, 0);
        put32(out, 0);
        return out + data;
    }
    std::string group(std::uint32_t label, std::uint32_t type, const std::string& inside) {
        std::string out;
        putTag(out, "GRUP");
        put32(out, static_cast<std::uint32_t>(inside.size() + 24));
        put32(out, label);
        put32(out, type);
        put32(out, 0);
        put32(out, 0);
        return out + inside;
    }

    // XCLC -3, 7; XCLW -512; XCWT 00012345, packed by zlib at level 9 (one fixed-code block)
    constexpr std::uint8_t kPackedCell[]{ 0x78, 0xDA, 0x8B, 0x70, 0xF6, 0x71, 0xE6, 0x61, 0xF8, 0xFB, 0xFF, 0xFF, 0x7F, 0x76, 0x06, 0x08, 0x88, 0x70, 0xF6, 0x09,
        0x67, 0x01, 0x31, 0x8E, 0x44, 0x38, 0x87, 0x87, 0xB0, 0x30, 0xB8, 0x2A, 0x33, 0x32, 0x00, 0x00, 0xD2, 0x6A, 0x08, 0xF1 };
    // "XCLW<i * 7 % 97>;" for i below 600, packed by zlib at level 9 (one dynamic-code block)
    constexpr std::uint8_t kPackedText[]{ 0x78, 0xDA, 0xED, 0xD2, 0x31, 0x6E, 0xC4, 0x20, 0x10, 0x86, 0xD1, 0x2B, 0xC5, 0x0C, 0x0C, 0xA0, 0x2D, 0xD3, 0xA6, 0xCF,
        0xDE, 0xFF, 0x24, 0x89, 0x78, 0x9C, 0x61, 0xAB, 0x69, 0xF8, 0xE5, 0xC2, 0x4F, 0x36, 0xFA, 0xDE, 0xDF, 0x3F, 0xBF, 0x5F, 0xAF, 0xF7, 0xFF, 0x39, 0xCF,
        0xF9, 0xF4, 0x33, 0xED, 0x31, 0xEB, 0x4C, 0x8C, 0x33, 0xBD, 0x99, 0x7D, 0x66, 0xE4, 0x99, 0x0C, 0x6F, 0x5F, 0x84, 0xB2, 0x28, 0x9B, 0xE2, 0x44, 0x3D,
        0xA8, 0x86, 0x6A, 0xA8, 0x40, 0x75, 0xD4, 0x40, 0x0D, 0x54, 0xA2, 0x26, 0x64, 0x52, 0x16, 0x65, 0x5F, 0xC5, 0x03, 0x1F, 0xD5, 0x50, 0x81, 0x0A, 0x54,
        0x47, 0x0D, 0xD4, 0x40, 0x25, 0x6A, 0x42, 0x26, 0x65, 0x51, 0xF6, 0x55, 0xC8, 0xAC, 0x87, 0xD5, 0x58, 0xC1, 0x0A, 0x56, 0x67, 0x0D, 0xD6, 0x60, 0x25,
        0x6B, 0x52, 0x16, 0x65, 0x51, 0x36, 0xC5, 0xF9, 0xDC, 0xDB, 0x62, 0x35, 0x56, 0xB0, 0x82, 0xD5, 0x59, 0x83, 0x95, 0xAC, 0x64, 0x4D, 0xCA, 0xBA, 0xB7,
        0x4D, 0xD9, 0xF7, 0x8B, 0xC8, 0xAC, 0x87, 0xD5, 0x58, 0xC1, 0xEA, 0xAC, 0xCE, 0x1A, 0xAC, 0x64, 0x25, 0x6B, 0x52, 0x16, 0x65, 0x51, 0xF6, 0xAD, 0x80,
        0xCC, 0x6A, 0xAC, 0xC6, 0x8A, 0xFB, 0x8F, 0xAC, 0xCE, 0x1A, 0xAC, 0x64, 0x25, 0x6B, 0x52, 0x16, 0x65, 0x53, 0x2A, 0xCE, 0x8A, 0xB3, 0xE2, 0xAC, 0x38,
        0x2B, 0xCE, 0x8A, 0xB3, 0xE2, 0xAC, 0x38, 0x2B, 0xCE, 0x8A, 0xB3, 0xE2, 0xAC, 0x38, 0x2B, 0xCE, 0x8F, 0xC6, 0xF9, 0x07, 0x1A, 0xD8, 0x5D, 0x41 };
}

int main() {
    // Lakes are still water that freezes; rivers are known by speed, by name or by both
    const WaterKind lake{};
    CHECK(WaterKind::Of({ "DefaultWater", 0.31f }) == lake);
    CHECK(WaterKind::Of({ "DefaultWaterNW", 0.69f }) == lake);
    CHECK(WaterKind::Of({ "DLC1FrostreachWaterNoFlow", 0.0f }) == lake);
    CHECK(WaterKind::Of({ "", 0.0f }) == lake);
    CHECK(WaterKind::Of({ "RiverWaterFlowNE", 2.88f }).current == 1.0f);
    CHECK(WaterKind::Of({ "RiverWaterFlowNE", 0.0f }).current == 1.0f);
    CHECK(WaterKind::Of({ "", 2.88f }).current == 1.0f);
    CHECK(WaterKind::Of({ "CreekWaterFlowShallow", 0.0f }).current == 1.0f);
    const float through = WaterKind::Of({ "GeirWaterFlow", 0.0f, true }).current;
    CHECK(through > 0.0f && through < 1.0f);
    // A marsh stays a marsh where it flows
    CHECK(WaterKind::Of({ "DefaultMarshWater", 0.32f }).marsh == 1.0f);
    const auto marsh = WaterKind::Of({ "MorthalWaterFlowBlend", 0.31f, true });
    CHECK(marsh.marsh == 1.0f && marsh.current < 0.5f);
    // Hot, harmful and unreal waters never freeze; puddles and troughs have no shore
    for (const auto* name : { "DefaultVolcanicWater", "LavaWater", "ShadowmereWater", "DLC1BloodWater", "DLCDwarvenPuzzleDungeonToxicWater" })
        CHECK(!WaterKind::Of({ name }).freezes);
    CHECK(!WaterKind::Of({ "SomeWater", 0.0f, false, true }).freezes);
    CHECK(WaterKind::Of({ "PuddleWaterLiteFog" }).puddle);
    CHECK(WaterKind::Of({ "HorseTroughWater01" }).puddle);
    CHECK(!WaterKind::Of({ "PondWater" }).puddle);
    // A river's record on a lake keeps no current
    CHECK(WaterKind::CurrentOver(1.0f, 5) == 1.0f);
    CHECK(WaterKind::CurrentOver(1.0f, 11) == 1.0f);
    CHECK(WaterKind::CurrentOver(1.0f, 14) == 0.0f);
    const float mouth = WaterKind::CurrentOver(1.0f, 12);
    CHECK(mouth > 0.0f && mouth < 1.0f);

    // Ice thickens by the published degree-days: bare ice 10 cm after 26, 30 cm after 125; snow slows it
    using namespace IceClimate;
    CHECK(within(Thicken(0.0f, 0.0f, 26.0f), 0.10f, 0.01f));
    CHECK(within(Thicken(0.0f, 0.0f, 125.0f), 0.30f, 0.02f));
    CHECK(Thicken(0.0f, 0.2f, 125.0f) < Thicken(0.0f, 0.0f, 125.0f));
    // Growing in two steps equals growing in one
    const float once = Thicken(0.0f, 0.05f, 60.0f);
    CHECK(within(Thicken(Thicken(0.0f, 0.05f, 25.0f), 0.05f, 35.0f), once, once * 0.001f));
    // Winter freezes what summer thaws; warm places never freeze; the coldest keep their ice all year
    constexpr float january = 0.5f, july = 6.5f;
    CHECK(IceAt(-1.0f, january).cover == 1.0f);
    CHECK(IceAt(-1.0f, july).thickness == 0.0f && IceAt(-1.0f, july).snow == 0.0f);
    for (float month = 0.0f; month < 12.0f; month += 1.0f)
        CHECK(IceAt(9.0f, month).thickness == 0.0f);
    CHECK(IceAt(-14.0f, july).cover == 1.0f);
    // The table matches the direct sum
    Table table;
    table.Build(2.25f);
    for (const float place : { -40.0f, -12.1f, -3.0f, 0.4f, 25.0f }) {
        const Ice looked = table.At(place);
        const Ice direct = IceAt(std::clamp(place, -30.0f, 20.0f), 2.25f);
        CHECK(within(looked.thickness, direct.thickness, 0.02f) && within(looked.snow, direct.snow, 0.02f));
    }

    // zlib: a fixed-code block and a dynamic-code block; a limit below the size, and a cut stream, are refused
    std::vector<std::uint8_t> out;
    CHECK(Inflate::Zlib(kPackedCell, out, 1024) && out.size() == 38);
    CHECK(std::string(out.begin(), out.begin() + 4) == "XCLC");
    std::string text;
    for (int i = 0; i < 600; ++i)
        text += "XCLW" + std::to_string(i * 7 % 97) + ";";
    out.clear();
    CHECK(Inflate::Zlib(kPackedText, out, 1 << 16) && std::string(out.begin(), out.end()) == text);
    out.clear();
    CHECK(!Inflate::Zlib(kPackedText, out, 100));
    out.clear();
    CHECK(!Inflate::Zlib(std::span(kPackedText, 60), out, 1 << 16));
    // Two fixed blocks separated by an empty stored block (zlib Z_SYNC_FLUSH).
    // The short-code lookup reads ahead into the next block's byte-aligned length.
    constexpr std::uint8_t flushed[]{ 0x78, 0x01, 0x9A, 0x30, 0x11, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0x4B, 0x4C, 0x4A, 0x06, 0x00, 0x07, 0x63, 0x02, 0x48 };
    CHECK(Inflate::Zlib(flushed, out, 5));
    CHECK(out == std::vector<std::uint8_t>({ 0x90, 0x91, 'a', 'b', 'c' }));
    CHECK(!Inflate::Zlib(std::span(flushed, 7), out, 5));

    // A plugin's exterior cells of one world: a plain cell with water and its land, a packed cell with no Has Water flag and a land in a
    // group labelled for another cell after it, and a cell of another world left out
    struct Grid { std::int32_t x, y; std::uint32_t flags; };
    std::string heights = raw(10.0f);
    std::string steps(33 * 33, '\0');
    steps[5 * 33] = static_cast<char>(-3);      // the rows from the sixth start 3 lower
    steps[5 * 33 + 4] = static_cast<char>(-2);  // and the sixth row's fifth point 2 lower again
    heights += steps;
    const std::string plain = record("CELL", 0, 0x101, field("DATA", raw(std::uint16_t{ 0x02 })) + field("XCLC", raw(Grid{ 2, -1, 0 })) + field("XCLW", raw(-1200.0f)) +
                                                           field("XCWT", raw(0x00000018u)));
    const std::string land = record("LAND", 0, 0x102, field("VHGT", heights + std::string(3, '\0')));
    const std::string packed = record("CELL", EspCells::Detail::kCompressed, 0x103, raw(38u) + std::string(std::begin(kPackedCell), std::end(kPackedCell)));
    const std::string other = record("CELL", 0, 0x104, field("XCLC", raw(Grid{ 9, 9, 0 })) + field("XCLW", raw(5.0f)));
    const std::string world = record("WRLD", 0, 0x3C, "") + group(0x3C, 1, group(0, 4, group(0, 5, plain + group(0x101, 6, land) + packed + group(0x999, 6, land)))) +
                              record("WRLD", 0, 0x50, "") + group(0x50, 1, other);
    std::istringstream file(record("TES4", 0, 0, field("HEDR", std::string(12, '\0'))) + group(0x444C5257 /* WRLD */, 0, world));
    EspCells::Cells cells;
    const std::function<std::uint32_t(std::uint32_t)> same = [](std::uint32_t a_form) { return a_form; };
    CHECK(EspCells::ReadWorld(file, 0x3C, same, cells));
    CHECK(cells.size() == 2 && !cells.contains(EspCells::Key(9, 9)));
    const auto& first = cells.at(EspCells::Key(2, -1));
    CHECK(first.hasCell && first.hasWater && first.height && *first.height == -1200.0f && first.water == 0x18);
    CHECK(first.lowestLand && *first.lowestLand == (10.0f - 3.0f - 2.0f) * 8.0f);
    const auto& second = cells.at(EspCells::Key(-3, 7));
    CHECK(second.hasCell && !second.hasWater && second.height && *second.height == -512.0f && second.water == 0x00012345 && !second.lowestLand);
    // A group or record that does not fit its group ends the reading, never loops: a group of size 0 among the world's records, and among a
    // world's children a group of size 0 and a record whose size wraps 32 bits with its header
    const auto bare = [](const char (&tag)[5], std::uint32_t size) {
        std::string out;
        putTag(out, tag);
        put32(out, size);
        for (int i = 0; i < 4; ++i)
            put32(out, 0);
        return out;
    };
    const std::string tes4 = record("TES4", 0, 0, field("HEDR", std::string(12, '\0')));
    // A CELL header straddles the first 64 KiB read, followed by a LAND record too large
    // for the window, then another CELL. All reads stay within the world group.
    const std::string gap = record("REFR", 0, 0, std::string(65536 - 24 - 10, '\0'));
    const std::string largeLand = record("LAND", 0, 0x102, field("VTXT", std::string(65535, '\0')) + field("VHGT", heights));
    const std::string boundary = tes4 + group(0x444C5257, 0, group(0x3C, 1, gap + plain + group(0x101, 6, largeLand) + packed));
    std::istringstream across(boundary);
    EspCells::Cells readBack;
    CHECK(EspCells::ReadWorld(across, 0x3C, same, readBack));
    CHECK(readBack.size() == 2 && readBack.at(EspCells::Key(2, -1)).lowestLand == first.lowestLand);
    CHECK(readBack.at(EspCells::Key(-3, 7)).water == second.water);
    std::istringstream cut(boundary.substr(0, boundary.size() - packed.size() + 12));
    readBack.clear();
    CHECK(EspCells::ReadWorld(cut, 0x3C, same, readBack));
    CHECK(readBack.size() == 1 && readBack.at(EspCells::Key(2, -1)).lowestLand == first.lowestLand);
    std::istringstream emptyGroup(tes4 + group(0x444C5257, 0, record("WRLD", 0, 0x3C, "") + bare("GRUP", 0)));
    EspCells::Cells stopped;
    CHECK(!EspCells::ReadWorld(emptyGroup, 0x3C, same, stopped) && stopped.empty());
    std::istringstream emptyChild(tes4 + group(0x444C5257, 0, record("WRLD", 0, 0x3C, "") + group(0x3C, 1, bare("GRUP", 0) + plain)));
    CHECK(EspCells::ReadWorld(emptyChild, 0x3C, same, stopped) && stopped.empty());
    std::istringstream wrapped(tes4 + group(0x444C5257, 0, record("WRLD", 0, 0x3C, "") + group(0x3C, 1, bare("CELL", 0xFFFFFFE8u) + plain)));
    CHECK(EspCells::ReadWorld(wrapped, 0x3C, same, stopped) && stopped.empty());
    // Not a plugin
    std::istringstream junk("not a plugin at all, just text that runs on");
    EspCells::Cells none;
    CHECK(!EspCells::ReadWorld(junk, 0x3C, same, none) && none.empty());
    std::puts("ice data checks passed");
    return 0;
}
