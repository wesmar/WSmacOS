// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "image/Bzip2.h"
#include <algorithm>
#include <array>
#include <numeric>

namespace WM::Image {
namespace {

struct Corrupt {};  // thrown inside this file only

constexpr std::uint64_t kBlock = 0x314159265359, kEnd = 0x177245385090;
constexpr std::size_t kMostSymbols = 258, kGroup = 50, kMostTables = 6;
constexpr int kLongest = 20;

class Bits {
public:
    explicit Bits(std::span<const std::uint8_t> data) : m_data(data) {}
    std::uint32_t Take(int count) {
        while (m_count < count) {
            if (m_at == m_data.size()) throw Corrupt{};
            m_bits = m_bits << 8 | m_data[m_at++];
            m_count += 8;
        }
        m_count -= count;
        return static_cast<std::uint32_t>(m_bits >> m_count & ((1ull << count) - 1));
    }
    std::uint64_t Take48() {
        const std::uint64_t high = Take(24);
        return high << 24 | Take(24);
    }

private:
    std::span<const std::uint8_t> m_data;
    std::size_t m_at = 0;
    std::uint64_t m_bits = 0;
    int m_count = 0;
};

// Codes as long as `lengths` says, given out in the order of the symbols.
struct Table {
    std::array<std::uint32_t, kLongest + 2> first{}, count{}, index{};
    std::vector<std::uint16_t> symbols;

    explicit Table(const std::vector<std::uint8_t>& lengths) {
        for (const std::uint8_t length : lengths) ++count[length];
        std::uint32_t code = 0, at = 0;
        for (int length = 1; length <= kLongest; ++length) {
            first[length] = code;
            index[length] = at;
            code = (code + count[length]) << 1;
            at += count[length];
        }
        for (int length = 1; length <= kLongest; ++length)
            for (std::size_t i = 0; i < lengths.size(); ++i)
                if (lengths[i] == length) symbols.push_back(static_cast<std::uint16_t>(i));
    }
    std::uint32_t Read(Bits& bits) const {
        std::uint32_t code = 0;
        for (int length = 1; length <= kLongest; ++length) {
            code = code << 1 | bits.Take(1);
            if (code >= first[length] && code - first[length] < count[length]) return symbols[index[length] + code - first[length]];
        }
        throw Corrupt{};
    }
};

// One block, sorted and packed: back into the order that it had.
void Block(Bits& bits, std::size_t most, std::vector<std::uint8_t>& out, std::size_t limit) {
    (void)bits.Take(32);                 // its sum
    if (bits.Take(1)) throw Corrupt{};   // of a kind that nobody has written since 1996
    const std::uint32_t origin = bits.Take(24);
    std::vector<std::uint8_t> front;  // the bytes that occur, the last one used first
    const std::uint32_t groups = bits.Take(16);
    for (std::uint32_t i = 0; i < 16; ++i)
        if (groups & 0x8000u >> i)
            for (std::uint32_t j = 0, some = bits.Take(16); j < 16; ++j)
                if (some & 0x8000u >> j) front.push_back(static_cast<std::uint8_t>(i * 16 + j));
    if (front.empty()) throw Corrupt{};
    const std::size_t symbols = front.size() + 2, tables = bits.Take(3), choices = bits.Take(15);
    if (tables < 2 || tables > kMostTables || !choices) throw Corrupt{};
    std::array<std::uint8_t, kMostTables> recent{};
    std::iota(recent.begin(), recent.end(), std::uint8_t{0});
    std::vector<std::uint8_t> chosen(choices);
    for (std::uint8_t& choice : chosen) {
        std::size_t back = 0;
        while (bits.Take(1))
            if (++back >= tables) throw Corrupt{};
        std::rotate(recent.begin(), recent.begin() + static_cast<std::ptrdiff_t>(back), recent.begin() + static_cast<std::ptrdiff_t>(back) + 1);
        choice = recent[0];
    }
    std::vector<Table> codes;
    for (std::size_t i = 0; i < tables; ++i) {
        std::vector<std::uint8_t> lengths(symbols);
        int length = static_cast<int>(bits.Take(5));
        for (std::uint8_t& one : lengths) {
            while (bits.Take(1)) length += bits.Take(1) ? -1 : 1;
            if (length < 1 || length > kLongest) throw Corrupt{};
            one = static_cast<std::uint8_t>(length);
        }
        codes.emplace_back(lengths);
    }

    std::vector<std::uint32_t> sorted;  // the byte, and from bit 8 on where the next one is
    sorted.reserve(most);
    std::array<std::uint32_t, 256> count{};
    std::size_t run = 0, weight = 1;
    for (std::size_t read = 0;; ++read) {
        if (read / kGroup >= choices) throw Corrupt{};
        const std::uint32_t symbol = codes[chosen[read / kGroup]].Read(bits);
        if (symbol < 2) {  // the front byte, so many times: a number of its own kind
            if (weight > most) throw Corrupt{};
            run += weight << symbol;
            weight <<= 1;
            continue;
        }
        if (run) {
            if (run > most - sorted.size()) throw Corrupt{};
            sorted.insert(sorted.end(), run, front[0]);
            count[front[0]] += static_cast<std::uint32_t>(run);
            run = 0;
            weight = 1;
        }
        if (symbol == symbols - 1) break;
        if (sorted.size() == most) throw Corrupt{};
        const auto at = front.begin() + static_cast<std::ptrdiff_t>(symbol) - 1;
        std::rotate(front.begin(), at, at + 1);
        sorted.push_back(front[0]);
        ++count[front[0]];
    }
    if (origin >= sorted.size()) throw Corrupt{};
    std::array<std::uint32_t, 256> next{};
    std::exclusive_scan(count.begin(), count.end(), next.begin(), 0u);
    for (std::uint32_t i = 0; i < sorted.size(); ++i) sorted[next[sorted[i] & 0xFF]++] |= i << 8;

    std::uint32_t at = sorted[origin] >> 8;
    int same = 0, last = -1;
    for (std::size_t i = 0; i < sorted.size(); ++i) {
        const auto byte = static_cast<std::uint8_t>(sorted[at]);
        at = sorted[at] >> 8;
        if (same == 4) {  // after four equal ones stands how many more there are
            if (byte > limit - out.size()) throw Corrupt{};
            out.insert(out.end(), byte, static_cast<std::uint8_t>(last));
            same = 0;
            last = -1;
            continue;
        }
        if (out.size() == limit) throw Corrupt{};
        out.push_back(byte);
        same = byte == last ? same + 1 : 1;
        last = byte;
    }
}

}  // namespace

bool DecompressBzip2(std::span<const std::uint8_t> data, std::vector<std::uint8_t>& out, std::size_t limit) {
    try {
        Bits bits(data);
        if (bits.Take(24) != 0x425A68) return false;  // "BZh"
        const std::uint32_t level = bits.Take(8) - '0';
        if (level < 1 || level > 9) return false;
        for (const std::size_t end = out.size() + limit;;) {
            const std::uint64_t kind = bits.Take48();
            if (kind == kEnd) return true;
            if (kind != kBlock) return false;
            Block(bits, level * 100'000, out, end);
        }
    } catch (const Corrupt&) {
        return false;
    }
}

}  // namespace WM::Image
