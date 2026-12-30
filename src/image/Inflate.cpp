// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "image/Inflate.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <memory>
#include <vector>

namespace WM::Image {
namespace {

struct Corrupt {};  // thrown inside this file only

constexpr std::size_t kWindow = 32768, kRoom = 8 * kWindow;
constexpr unsigned kQuick = 10, kLongest = 15;  // bits of a code: so many are looked up at once
constexpr std::size_t kLetters = 288, kDistances = 32;

class Bits {
public:
    explicit Bits(std::span<const std::uint8_t> data) : m_data(data) {}
    void Fill() {
        while (m_count <= 56 && m_at < m_data.size()) {
            m_bits |= static_cast<std::uint64_t>(m_data[m_at++]) << m_count;
            m_count += 8;
        }
    }
    [[nodiscard]] std::uint32_t Look(unsigned count) const { return static_cast<std::uint32_t>(m_bits & ((1ull << count) - 1)); }
    void Drop(unsigned count) {
        if (count > m_count) throw Corrupt{};
        m_bits >>= count;
        m_count -= count;
    }
    std::uint32_t Take(unsigned count) {  // at most 16, after a Fill at most 56 in all
        const std::uint32_t bits = Look(count);
        Drop(count);
        return bits;
    }
    // Whole bytes from here on.
    std::span<const std::uint8_t> Bytes(std::size_t count) {
        Drop(m_count % 8);
        m_at -= m_count / 8;
        m_bits = 0;
        m_count = 0;
        if (count > m_data.size() - m_at) throw Corrupt{};
        const auto bytes = m_data.subspan(m_at, count);
        m_at += count;
        return bytes;
    }

private:
    std::span<const std::uint8_t> m_data;
    std::size_t m_at = 0;
    std::uint64_t m_bits = 0;
    unsigned m_count = 0;
};

class Codes {
public:
    explicit Codes(std::span<const std::uint8_t> lengths) {
        for (const std::uint8_t length : lengths) ++m_count[length];
        m_count[0] = 0;
        std::array<std::uint16_t, kLongest + 2> first{}, code{};
        int left = 1;
        for (unsigned length = 1; length <= kLongest; ++length) {
            left = 2 * left - m_count[length];
            if (left < 0) throw Corrupt{};
            first[length + 1] = static_cast<std::uint16_t>(first[length] + m_count[length]);
            code[length + 1] = static_cast<std::uint16_t>((code[length] + m_count[length]) << 1);
        }
        for (std::size_t symbol = 0; symbol < lengths.size(); ++symbol) {
            const unsigned length = lengths[symbol];
            if (!length) continue;
            m_symbols[first[length]++] = static_cast<std::uint16_t>(symbol);
            if (std::uint32_t bits = code[length]++; length <= kQuick) {
                std::uint32_t turned = 0;  // a code begins with its highest bit
                for (unsigned i = 0; i < length; ++i, bits >>= 1) turned = turned << 1 | (bits & 1);
                for (; turned < m_quick.size(); turned += 1u << length) m_quick[turned] = static_cast<std::uint16_t>(symbol << 4 | length);
            }
        }
    }
    std::uint32_t Read(Bits& bits) const {
        if (const std::uint32_t entry = m_quick[bits.Look(kQuick)]) {
            bits.Drop(entry & 15);
            return entry >> 4;
        }
        std::uint32_t code = 0, first = 0, index = 0;
        const std::uint32_t ahead = bits.Look(kLongest);
        for (unsigned length = 1; length <= kLongest; ++length) {
            code |= ahead >> (length - 1) & 1;
            const std::uint32_t count = m_count[length];
            if (code < first + count) {
                bits.Drop(length);
                return m_symbols[index + code - first];
            }
            index += count;
            first = (first + count) << 1;
            code <<= 1;
        }
        throw Corrupt{};
    }

private:
    std::array<std::uint16_t, 1u << kQuick> m_quick{};  // the symbol, and in the lowest four bits the length; 0: a longer one
    std::array<std::uint16_t, kLongest + 1> m_count{};
    std::array<std::uint16_t, kLetters> m_symbols{};
};

class Output {
public:
    explicit Output(const TakeFn& take) : m_take(take), m_room(std::make_unique_for_overwrite<std::uint8_t[]>(kRoom + kSpare)) {}
    // Whether more is wanted. Afterwards there is room for a whole match.
    bool Flush(bool last) {
        if (!last && m_at < kRoom) return true;
        const bool more = m_take({m_room.get() + m_told, m_at - m_told});
        if (m_at >= kRoom) {
            std::memmove(m_room.get(), m_room.get() + m_at - kWindow, kWindow);
            m_at = kWindow;
            m_full = true;
        }
        m_told = m_at;
        return more;
    }
    void Add(std::uint8_t byte) { m_room[m_at++] = byte; }
    void Repeat(std::size_t distance, std::size_t count) {
        if (distance > (m_full ? kWindow : m_at)) throw Corrupt{};
        std::uint8_t* const to = m_room.get() + m_at;
        if (distance >= count) std::memcpy(to, to - distance, count);
        else for (std::size_t i = 0; i < count; ++i) to[i] = to[i - distance];
        m_at += count;
    }

private:
    static constexpr std::size_t kSpare = 258;  // the longest match
    const TakeFn& m_take;
    std::unique_ptr<std::uint8_t[]> m_room;
    std::size_t m_at = 0, m_told = 0;
    bool m_full = false;
};

constexpr std::array<std::uint16_t, 29> kLengthBase{3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                                    31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
constexpr std::array<std::uint8_t, 29> kLengthExtra{0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
constexpr std::array<std::uint16_t, 30> kDistanceBase{1,   2,   3,   4,   5,   7,    9,    13,   17,   25,   33,   49,   65,    97,    129,
                                                      193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};

bool Packed(Bits& bits, const Codes& letters, const Codes& distances, Output& out) {
    while (out.Flush(false)) {
        bits.Fill();
        std::uint32_t symbol = letters.Read(bits);
        if (symbol < 256) {
            out.Add(static_cast<std::uint8_t>(symbol));
            continue;
        }
        if (symbol == 256) return true;
        if ((symbol -= 257) >= kLengthBase.size()) throw Corrupt{};
        const std::size_t count = kLengthBase[symbol] + bits.Take(kLengthExtra[symbol]);
        const std::uint32_t far = distances.Read(bits);
        if (far >= kDistanceBase.size()) throw Corrupt{};
        out.Repeat(kDistanceBase[far] + std::size_t{bits.Take(far < 2 ? 0 : far / 2 - 1)}, count);
    }
    return false;
}

const std::pair<Codes, Codes>& FixedCodes() {
    static const auto codes = [] {
        std::array<std::uint8_t, kLetters> letters{};
        for (std::size_t i = 0; i < kLetters; ++i) letters[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
        std::array<std::uint8_t, kDistances> distances{};
        distances.fill(5);
        return std::pair{Codes(letters), Codes(distances)};
    }();
    return codes;
}

std::pair<Codes, Codes> ReadCodes(Bits& bits) {
    bits.Fill();
    const std::size_t letters = bits.Take(5) + 257, distances = bits.Take(5) + 1, own = bits.Take(4) + 4;
    constexpr std::uint8_t kOrder[]{16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    std::array<std::uint8_t, 19> ofLengths{};
    for (std::size_t i = 0; i < own; ++i) {
        bits.Fill();
        ofLengths[kOrder[i]] = static_cast<std::uint8_t>(bits.Take(3));
    }
    const Codes codes(ofLengths);
    if (letters > 286 || distances > 30) throw Corrupt{};
    std::array<std::uint8_t, 316> lengths{};
    for (std::size_t at = 0; at < letters + distances;) {
        bits.Fill();
        const std::uint32_t symbol = codes.Read(bits);
        if (symbol < 16) {
            lengths[at++] = static_cast<std::uint8_t>(symbol);
            continue;
        }
        if (symbol == 16 && !at) throw Corrupt{};
        const std::uint8_t value = symbol == 16 ? lengths[at - 1] : std::uint8_t{0};
        const std::size_t count = symbol == 16 ? 3 + bits.Take(2) : symbol == 17 ? 3 + bits.Take(3) : 11 + bits.Take(7);
        if (count > letters + distances - at) throw Corrupt{};
        std::fill_n(lengths.begin() + static_cast<std::ptrdiff_t>(at), count, value);
        at += count;
    }
    const std::span all(lengths);
    return {Codes(all.first(letters)), Codes(all.subspan(letters, distances))};
}

}  // namespace

bool Inflate(std::span<const std::uint8_t> data, const TakeFn& take) {
    try {
        Bits bits(data);
        Output out(take);
        for (bool last = false; !last;) {
            bits.Fill();
            last = bits.Take(1) != 0;
            const std::uint32_t kind = bits.Take(2);
            if (kind == 0) {
                const auto head = bits.Bytes(4);
                const std::size_t size = head[0] | head[1] << 8;
                if (size != (~(head[2] | head[3] << 8) & 0xFFFF)) return false;
                for (const std::uint8_t byte : bits.Bytes(size)) {
                    if (!out.Flush(false)) return true;
                    out.Add(byte);
                }
            } else if (kind == 1 || kind == 2) {
                const auto codes = kind == 1 ? FixedCodes() : ReadCodes(bits);
                if (!Packed(bits, codes.first, codes.second, out)) return true;
            } else return false;
        }
        (void)out.Flush(true);
        return true;
    } catch (const Corrupt&) {
        return false;
    }
}

}  // namespace WM::Image
