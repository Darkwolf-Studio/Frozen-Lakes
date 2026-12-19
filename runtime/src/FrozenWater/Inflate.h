#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

/** @brief A zlib stream (RFC 1950 / 1951) unpacked: what a plugin file's compressed records hold. Game-free; the decoder is the plain
 * canonical-Huffman walk of the deflate format, one bit at a time, which is enough for the few thousand land records read once. */
namespace Inflate
{
    namespace Detail
    {
        struct Bits
        {
            std::span<const std::uint8_t> in;
            std::size_t at = 0;
            std::uint32_t buffer = 0;
            int count = 0;
            bool broken = false;

            std::uint32_t Take(int a_count)
            {
                while (count < a_count) {
                    if (at >= in.size()) {
                        broken = true;
                        return 0;
                    }
                    buffer |= static_cast<std::uint32_t>(in[at++]) << count;
                    count += 8;
                }
                const std::uint32_t value = buffer & ((1u << a_count) - 1u);
                buffer >>= a_count;
                count -= a_count;
                return value;
            }
        };

        struct Huffman
        {
            std::array<std::uint16_t, 16> count{};
            std::vector<std::uint16_t> symbol;

            // False when the lengths over-fill the code space
            bool Build(std::span<const std::uint8_t> a_lengths)
            {
                count.fill(0);
                for (const auto length : a_lengths)
                    ++count[length];
                int left = 1;
                for (std::size_t length = 1; length < count.size(); ++length) {
                    left = left * 2 - count[length];
                    if (left < 0)
                        return false;
                }
                std::array<std::uint16_t, 16> offset{};
                for (std::size_t length = 1; length + 1 < count.size(); ++length)
                    offset[length + 1] = static_cast<std::uint16_t>(offset[length] + count[length]);
                symbol.assign(a_lengths.size(), 0);
                for (std::size_t i = 0; i < a_lengths.size(); ++i)
                    if (a_lengths[i] != 0)
                        symbol[offset[a_lengths[i]]++] = static_cast<std::uint16_t>(i);
                return true;
            }

            int Decode(Bits& a_bits) const
            {
                int code = 0, first = 0, index = 0;
                for (std::size_t length = 1; length < count.size(); ++length) {
                    code |= static_cast<int>(a_bits.Take(1));
                    const int here = count[length];
                    if (code - here < first)
                        return symbol[static_cast<std::size_t>(index + code - first)];
                    index += here;
                    first = (first + here) << 1;
                    code <<= 1;
                }
                return -1;
            }
        };

        inline constexpr std::array<std::uint16_t, 29> kLengthBase{ 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
        inline constexpr std::array<std::uint8_t, 29> kLengthExtra{ 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
        inline constexpr std::array<std::uint16_t, 30> kDistanceBase{ 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193,
            12289, 16385, 24577 };
        inline constexpr std::array<std::uint8_t, 30> kDistanceExtra{ 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13 };

        inline bool Codes(Bits& a_bits, const Huffman& a_literals, const Huffman& a_distances, std::vector<std::uint8_t>& a_out, std::size_t a_limit)
        {
            for (;;) {
                const int symbol = a_literals.Decode(a_bits);
                if (symbol < 0 || a_bits.broken)
                    return false;
                if (symbol < 256) {
                    if (a_out.size() >= a_limit)
                        return false;
                    a_out.push_back(static_cast<std::uint8_t>(symbol));
                    continue;
                }
                if (symbol == 256)
                    return true;
                const std::size_t lengthCode = static_cast<std::size_t>(symbol - 257);
                if (lengthCode >= kLengthBase.size())
                    return false;
                const std::size_t length = kLengthBase[lengthCode] + a_bits.Take(kLengthExtra[lengthCode]);
                const int distanceCode = a_distances.Decode(a_bits);
                if (distanceCode < 0 || static_cast<std::size_t>(distanceCode) >= kDistanceBase.size())
                    return false;
                const std::size_t distance = kDistanceBase[static_cast<std::size_t>(distanceCode)] + a_bits.Take(kDistanceExtra[static_cast<std::size_t>(distanceCode)]);
                if (a_bits.broken || distance > a_out.size() || a_out.size() + length > a_limit)
                    return false;
                for (std::size_t i = 0; i < length; ++i)
                    a_out.push_back(a_out[a_out.size() - distance]);
            }
        }
    }

    /** @brief Unpacks a zlib stream of at most a_limit bytes into a_out; false on a broken or oversized stream. */
    inline bool Zlib(std::span<const std::uint8_t> a_in, std::vector<std::uint8_t>& a_out, std::size_t a_limit)
    {
        using namespace Detail;
        a_out.clear();
        if (a_in.size() < 2 || (a_in[0] & 0x0F) != 8 || ((a_in[0] << 8) | a_in[1]) % 31 != 0 || (a_in[1] & 0x20))
            return false;
        Bits bits{ .in = a_in.subspan(2) };
        Huffman literals, distances;
        for (bool last = false; !last;) {
            last = bits.Take(1) != 0;
            const std::uint32_t type = bits.Take(2);
            if (bits.broken)
                return false;
            if (type == 0) {
                bits.buffer = 0;
                bits.count = 0;
                if (bits.at + 4 > bits.in.size())
                    return false;
                const std::size_t length = bits.in[bits.at] | static_cast<std::size_t>(bits.in[bits.at + 1]) << 8;
                bits.at += 4;
                if (bits.at + length > bits.in.size() || a_out.size() + length > a_limit)
                    return false;
                a_out.insert(a_out.end(), bits.in.begin() + static_cast<std::ptrdiff_t>(bits.at), bits.in.begin() + static_cast<std::ptrdiff_t>(bits.at + length));
                bits.at += length;
                continue;
            }
            std::array<std::uint8_t, 320> lengths{};
            std::size_t literalCount = 288, distanceCount = 30;
            if (type == 1) {
                for (std::size_t i = 0; i < 288; ++i)
                    lengths[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
                for (std::size_t i = 0; i < 30; ++i)
                    lengths[288 + i] = 5;
            } else if (type == 2) {
                literalCount = bits.Take(5) + 257;
                distanceCount = bits.Take(5) + 1;
                const std::size_t codeCount = bits.Take(4) + 4;
                constexpr std::array<std::uint8_t, 19> order{ 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
                std::array<std::uint8_t, 19> codeLengths{};
                for (std::size_t i = 0; i < codeCount; ++i)
                    codeLengths[order[i]] = static_cast<std::uint8_t>(bits.Take(3));
                Huffman codes;
                if (literalCount > 286 || distanceCount > 30 || !codes.Build(codeLengths))
                    return false;
                for (std::size_t i = 0; i < literalCount + distanceCount;) {
                    const int symbol = codes.Decode(bits);
                    if (symbol < 0 || bits.broken)
                        return false;
                    if (symbol < 16) {
                        lengths[i++] = static_cast<std::uint8_t>(symbol);
                        continue;
                    }
                    std::uint8_t repeated = 0;
                    std::size_t times = 0;
                    if (symbol == 16) {
                        if (i == 0)
                            return false;
                        repeated = lengths[i - 1];
                        times = 3 + bits.Take(2);
                    } else {
                        times = symbol == 17 ? 3 + bits.Take(3) : 11 + bits.Take(7);
                    }
                    if (i + times > literalCount + distanceCount)
                        return false;
                    while (times--)
                        lengths[i++] = repeated;
                }
                if (lengths[256] == 0)
                    return false;
            } else {
                return false;
            }
            if (!literals.Build(std::span(lengths).first(literalCount)) || !distances.Build(std::span(lengths).subspan(literalCount, distanceCount)))
                return false;
            if (!Codes(bits, literals, distances, a_out, a_limit))
                return false;
        }
        return !bits.broken;
    }
}
