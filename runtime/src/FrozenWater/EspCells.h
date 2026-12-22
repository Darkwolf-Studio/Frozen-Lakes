#pragma once

#include "Inflate.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <functional>
#include <istream>
#include <limits>
#include <optional>
#include <unordered_map>
#include <vector>

/** @brief One plugin file's exterior cells of one worldspace, read straight off the file: each cell's water (its Has Water flag, its XCLW
 * height, its XCWT water record) and its land's lowest point (LAND's VHGT). Game-free: the file is read with the standard library, so no file object of the
 * game is touched off its own threads. */
namespace EspCells
{
    struct Cell
    {
        bool hasCell = false;  // this file holds the cell's record
        bool hasWater = false;  // the record's DATA flags say it has water
        std::optional<float> height;  // XCLW as written (none: the worldspace's default)
        std::uint32_t water = 0;  // XCWT, as the game numbers it
        std::optional<float> lowestLand;  // this file holds the cell's land
    };

    using Cells = std::unordered_map<std::int64_t, Cell>;

    constexpr std::int64_t Key(std::int32_t a_x, std::int32_t a_y)
    {
        return static_cast<std::int64_t>(a_x) << 32 | static_cast<std::uint32_t>(a_y);
    }

    namespace Detail
    {
        constexpr std::uint32_t Tag(const char (&a_name)[5])
        {
            return static_cast<std::uint32_t>(a_name[0]) | static_cast<std::uint32_t>(a_name[1]) << 8 | static_cast<std::uint32_t>(a_name[2]) << 16 |
                   static_cast<std::uint32_t>(a_name[3]) << 24;
        }

        struct Header
        {
            std::uint32_t type = 0;
            std::uint32_t size = 0;  // a record's data, or a group's whole size with its header
            std::uint32_t flags = 0;  // a record's flags, or a group's label
            std::uint32_t id = 0;  // a record's form, or a group's type
        };

        inline constexpr std::uint32_t kHeaderSize = 24;
        inline constexpr std::uint32_t kCompressed = 0x00040000;
        inline constexpr std::uint32_t kHeightPoints = 33;
        inline constexpr std::uint8_t kHasWater = 0x02;  // a CELL's DATA flag

        inline bool Read(std::istream& a_file, std::uint64_t a_at, void* a_out, std::size_t a_size)
        {
            a_file.clear();
            a_file.seekg(static_cast<std::streamoff>(a_at));
            a_file.read(static_cast<char*>(a_out), static_cast<std::streamsize>(a_size));
            return a_file.gcount() == static_cast<std::streamsize>(a_size);
        }

        // Within a selected world, thousands of small records follow each other closely. Keep one
        // bounded window there, leaving the sparse top-level group probes as direct reads.
        struct Window
        {
            std::istream& file;
            std::uint64_t end;
            std::vector<char> bytes = std::vector<char>(64 * 1024);
            std::uint64_t start = 0;
            std::size_t valid = 0;
        };

        inline bool Read(Window& a_window, std::uint64_t a_at, void* a_out, std::size_t a_size)
        {
            if (a_at > a_window.end || a_size > a_window.end - a_at)
                return false;
            if (!a_size || a_size > a_window.bytes.size())
                return Read(a_window.file, a_at, a_out, a_size);
            if (a_at < a_window.start || a_at + a_size > a_window.start + a_window.valid) {
                const auto wanted = std::min<std::uint64_t>(a_window.bytes.size(), a_window.end - a_at);
                Read(a_window.file, a_at, a_window.bytes.data(), static_cast<std::size_t>(wanted));
                a_window.start = a_at;
                a_window.valid = static_cast<std::size_t>(a_window.file.gcount());
                if (a_window.valid < a_size)
                    return false;
            }
            std::memcpy(a_out, a_window.bytes.data() + (a_at - a_window.start), a_size);
            return true;
        }

        inline std::optional<Header> HeaderAt(auto& a_file, std::uint64_t a_at)
        {
            std::array<std::uint32_t, 6> raw{};
            if (!Read(a_file, a_at, raw.data(), kHeaderSize))
                return std::nullopt;
            return Header{ raw[0], raw[1], raw[2], raw[3] };
        }

        // Where the record or group at a_at ends, counted wide so no size wraps; none for a group smaller than its own header
        inline std::optional<std::uint64_t> End(std::uint64_t a_at, const Header& a_header)
        {
            if (a_header.type == Tag("GRUP"))
                return a_header.size < kHeaderSize ? std::nullopt : std::optional<std::uint64_t>(a_at + a_header.size);
            return a_at + kHeaderSize + static_cast<std::uint64_t>(a_header.size);
        }

        // A record's fields, unpacked when the record is compressed
        inline std::optional<std::vector<std::uint8_t>> Fields(Window& a_file, std::uint64_t a_at, const Header& a_record)
        {
            constexpr std::uint32_t mostBytes = 1u << 24;
            if (a_record.size > mostBytes)
                return std::nullopt;
            std::vector<std::uint8_t> data(a_record.size);
            if (!Read(a_file, a_at + kHeaderSize, data.data(), data.size()))
                return std::nullopt;
            if (!(a_record.flags & kCompressed))
                return data;
            std::uint32_t unpacked = 0;
            if (data.size() < 4)
                return std::nullopt;
            std::memcpy(&unpacked, data.data(), 4);
            std::vector<std::uint8_t> out;
            // Avoid repeated growth on ordinary records without trusting a large size from the file.
            out.reserve(std::min<std::uint32_t>(unpacked, 64 * 1024));
            if (unpacked > mostBytes || !Inflate::Zlib(std::span(data).subspan(4), out, unpacked) || out.size() != unpacked)
                return std::nullopt;
            return out;
        }

        // Each field of a record: its type and its bytes (XXXX carries the size of a field over 65535 bytes)
        template <class F>
        void EachField(const std::vector<std::uint8_t>& a_data, F&& a_visit)
        {
            std::size_t at = 0;
            std::uint32_t bigSize = 0;
            while (at + 6 <= a_data.size()) {
                std::uint32_t type = 0;
                std::uint16_t size = 0;
                std::memcpy(&type, a_data.data() + at, 4);
                std::memcpy(&size, a_data.data() + at + 4, 2);
                at += 6;
                const std::size_t length = bigSize ? bigSize : size;
                bigSize = 0;
                if (at + length > a_data.size())
                    return;
                if (type == Tag("XXXX") && length == 4) {
                    std::memcpy(&bigSize, a_data.data() + at, 4);
                } else {
                    a_visit(type, std::span(a_data).subspan(at, length));
                }
                at += length;
            }
        }

        // A height map's lowest point: one height and then 33 x 33 steps, each row starting from the first point of the row before
        inline std::optional<float> LowestLand(std::span<const std::uint8_t> a_heights)
        {
            if (a_heights.size() < 4 + kHeightPoints * kHeightPoints)
                return std::nullopt;
            float rowStart = 0.0f;
            std::memcpy(&rowStart, a_heights.data(), 4);
            const auto* steps = reinterpret_cast<const std::int8_t*>(a_heights.data() + 4);
            float lowest = std::numeric_limits<float>::max();
            for (std::uint32_t y = 0; y < kHeightPoints; ++y) {
                rowStart += steps[y * kHeightPoints];
                float point = rowStart;
                for (std::uint32_t x = 0; x < kHeightPoints; ++x) {
                    if (x > 0)
                        point += steps[y * kHeightPoints + x];
                    lowest = std::min(lowest, point * 8.0f);
                }
            }
            return lowest;
        }

        struct Walk
        {
            Window file;
            const std::function<std::uint32_t(std::uint32_t)>& runtime;
            Cells& cells;
            std::optional<std::int64_t> cell;  // the exterior cell whose children follow
            std::uint32_t cellForm = 0;  // its record's form as the file numbers it: its children's groups are labelled with it

            void Record(std::uint64_t a_at, const Header& a_record)
            {
                if (a_record.type == Tag("CELL")) {
                    cell.reset();
                    const auto data = Fields(file, a_at, a_record);
                    if (!data)
                        return;
                    Cell found{ .hasCell = true, .hasWater = false, .height = std::nullopt, .water = 0, .lowestLand = std::nullopt };
                    std::optional<std::int64_t> key;
                    EachField(*data, [&](std::uint32_t a_type, std::span<const std::uint8_t> a_bytes) {
                        if (a_type == Tag("XCLC") && a_bytes.size() >= 8) {
                            std::array<std::int32_t, 2> grid{};
                            std::memcpy(grid.data(), a_bytes.data(), 8);
                            key = Key(grid[0], grid[1]);
                        } else if (a_type == Tag("DATA") && !a_bytes.empty()) {
                            found.hasWater = (a_bytes[0] & kHasWater) != 0;
                        } else if (a_type == Tag("XCLW") && a_bytes.size() >= 4) {
                            float height = 0.0f;
                            std::memcpy(&height, a_bytes.data(), 4);
                            found.height = height;
                        } else if (a_type == Tag("XCWT") && a_bytes.size() >= 4) {
                            std::memcpy(&found.water, a_bytes.data(), 4);
                            found.water = runtime(found.water);
                        }
                    });
                    if (!key)
                        return;
                    auto& kept = cells[*key];
                    kept.hasCell = true;
                    kept.hasWater = found.hasWater;
                    kept.height = found.height;
                    kept.water = found.water;
                    cell = key;
                    cellForm = a_record.id;
                } else if (a_record.type == Tag("LAND") && cell) {
                    const auto data = Fields(file, a_at, a_record);
                    if (!data)
                        return;
                    EachField(*data, [&](std::uint32_t a_type, std::span<const std::uint8_t> a_bytes) {
                        if (a_type == Tag("VHGT"))
                            cells[*cell].lowestLand = LowestLand(a_bytes);
                    });
                }
            }

            // Groups 1 (a world's children), 4 and 5 (cell blocks), 6 (a cell's children) and 9 (its temporary ones) are read, a cell's only
            // when labelled with the cell just read; the rest skipped. A group or record that does not fit inside its group ends the walk
            void Group(std::uint64_t a_at, std::uint64_t a_end)
            {
                for (std::uint64_t at = a_at; at + kHeaderSize <= a_end;) {
                    const auto header = HeaderAt(file, at);
                    const auto next = header ? End(at, *header) : std::nullopt;
                    if (!next || *next > a_end)
                        return;
                    if (header->type == Tag("GRUP")) {
                        const std::uint32_t groupType = header->id;
                        const bool cellChildren = (groupType == 6 || groupType == 9) && cell && header->flags == cellForm;
                        if (groupType == 1 || groupType == 4 || groupType == 5 || cellChildren)
                            Group(at + kHeaderSize, *next);
                    } else {
                        Record(at, *header);
                    }
                    at = *next;
                }
            }
        };
    }

    /** @brief Adds to a_cells what this file says of the exterior cells of the worldspace a_world (a later file's cell and land replace an
     * earlier's, as the game takes them); a_runtime turns the file's own form numbers into the game's. False when the file cannot be read
     * as a plugin. */
    inline bool ReadWorld(std::istream& a_file, std::uint32_t a_world, const std::function<std::uint32_t(std::uint32_t)>& a_runtime, Cells& a_cells)
    {
        using namespace Detail;
        const auto first = HeaderAt(a_file, 0);
        if (!first || first->type != Tag("TES4"))
            return false;
        std::uint64_t at = kHeaderSize + first->size;
        while (const auto header = HeaderAt(a_file, at)) {
            if (header->type != Tag("GRUP") || header->size < kHeaderSize)
                return false;
            if (header->flags == Tag("WRLD") && header->id == 0) {
                const std::uint64_t end = at + header->size;
                for (std::uint64_t inside = at + kHeaderSize; inside + kHeaderSize <= end;) {
                    const auto record = HeaderAt(a_file, inside);
                    const auto next = record ? End(inside, *record) : std::nullopt;
                    if (!next || *next > end)
                        return false;
                    // A world's children follow its record, labelled with its form
                    if (record->type == Tag("GRUP") && record->id == 1 && a_runtime(record->flags) == a_world) {
                        Walk walk{ .file = { a_file, *next }, .runtime = a_runtime, .cells = a_cells, .cell = std::nullopt };
                        walk.Group(inside + kHeaderSize, *next);
                    }
                    inside = *next;
                }
                return true;
            }
            at += header->size;
        }
        return true;
    }
}
