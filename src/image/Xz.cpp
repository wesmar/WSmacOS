// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "image/Xz.h"
#include "support/Text.h"
#include <algorithm>
#include <array>
#include <cstring>

namespace WM::Image {
namespace {

struct Corrupt {};  // thrown inside this file only: a read or write past the end, or an impossible value

class Input {
public:
    explicit Input(std::span<const std::uint8_t> data) : m_data(data) {}
    std::uint8_t Byte() {
        if (m_at == m_data.size()) throw Corrupt{};
        return m_data[m_at++];
    }
    std::span<const std::uint8_t> Take(std::size_t count) {
        if (count > m_data.size() - m_at) throw Corrupt{};
        m_at += count;
        return m_data.subspan(m_at - count, count);
    }
    std::uint32_t Big16() {
        const std::uint32_t high = Byte();
        return high << 8 | Byte();
    }
    std::uint64_t Number() {  // seven bits a byte, the lowest first
        std::uint64_t value = 0;
        for (int shift = 0; shift < 63; shift += 7) {
            const std::uint8_t byte = Byte();
            value |= static_cast<std::uint64_t>(byte & 0x7F) << shift;
            if (!(byte & 0x80)) return value;
        }
        throw Corrupt{};
    }
    [[nodiscard]] std::size_t at() const noexcept { return m_at; }

private:
    std::span<const std::uint8_t> m_data;
    std::size_t m_at = 0;
};

using Bit = std::uint16_t;  // the probability of a 0, of 2048
constexpr Bit kEven = 1024;

class RangeDecoder {
public:
    explicit RangeDecoder(std::span<const std::uint8_t> data) : m_next(data.data()), m_end(data.data() + data.size()) {
        if (data.size() < 5 || data[0] != 0) throw Corrupt{};
        ++m_next;
        for (int i = 0; i < 4; ++i) m_code = m_code << 8 | *m_next++;
    }
    unsigned Decode(Bit& bit) {
        Normalize();
        const std::uint32_t bound = (m_range >> 11) * bit;
        if (m_code < bound) {
            m_range = bound;
            bit = static_cast<Bit>(bit + ((2048 - bit) >> 5));
            return 0;
        }
        m_range -= bound;
        m_code -= bound;
        bit = static_cast<Bit>(bit - (bit >> 5));
        return 1;
    }
    unsigned Direct(int count) {
        unsigned value = 0;
        while (count--) {
            Normalize();
            m_range >>= 1;
            const unsigned bit = m_code >= m_range;
            if (bit) m_code -= m_range;
            value = value << 1 | bit;
        }
        return value;
    }
    unsigned Tree(Bit* bits, int depth) {
        unsigned node = 1;
        for (int i = 0; i < depth; ++i) node = node << 1 | Decode(bits[node]);
        return node - (1u << depth);
    }
    unsigned ReverseTree(Bit* bits, int depth) {
        unsigned node = 1, value = 0;
        for (int i = 0; i < depth; ++i) {
            const unsigned bit = Decode(bits[node]);
            node = node << 1 | bit;
            value |= bit << i;
        }
        return value;
    }

private:
    void Normalize() {
        if (m_range >= 1u << 24) return;
        if (m_next == m_end) throw Corrupt{};
        m_range <<= 8;
        m_code = m_code << 8 | *m_next++;
    }
    const std::uint8_t* m_next;
    const std::uint8_t* m_end;
    std::uint32_t m_range = 0xFFFFFFFF, m_code = 0;
};

struct LengthModel {
    Bit choice, choice2;
    Bit low[16][8], middle[16][8], high[256];
    unsigned Decode(RangeDecoder& in, unsigned position) {
        if (!in.Decode(choice)) return 2 + in.Tree(low[position], 3);
        if (!in.Decode(choice2)) return 10 + in.Tree(middle[position], 3);
        return 18 + in.Tree(high, 8);
    }
};

struct Model {  // every member is a probability, see Reset
    Bit match[12][16], repeat[12], repeat0[12], repeat1[12], repeat2[12], repeat0Long[12][16];
    Bit slot[4][64], distance[115], align[16];
    LengthModel length, repeatLength;
    Bit literal[0x300 << 4];
};

class Decoder {
public:
    Decoder(std::vector<std::uint8_t>& out, std::size_t limit) : m_out(out), m_begin(out.size()), m_limit(limit) {}

    void Lzma2(Input& in) {
        for (bool first = true;; first = false) {
            const std::uint8_t control = in.Byte();
            if (control == 0) return;
            if (first && control != 1 && control < 0xE0) throw Corrupt{};  // the dictionary starts empty
            if (control < 0x80) {  // stored
                if (control > 2) throw Corrupt{};
                const auto data = in.Take(in.Big16() + 1);
                Room(data.size());
                m_out.insert(m_out.end(), data.begin(), data.end());
                if (control == 1) m_dictionary = m_out.size() - data.size();
                continue;
            }
            if (control >= 0xE0) m_dictionary = m_out.size();
            const std::size_t unpacked = (static_cast<std::size_t>(control & 0x1F) << 16) + in.Big16() + 1, packed = in.Big16() + 1;
            if (control >= 0xC0) Properties(in.Byte());
            if (control >= 0xA0) Reset();
            Room(unpacked);
            Chunk(RangeDecoder(in.Take(packed)), unpacked);
        }
    }

private:
    void Room(std::size_t bytes) const {
        if (bytes > m_limit - (m_out.size() - m_begin)) throw Corrupt{};
    }
    void Properties(unsigned value) {
        if (value >= 9 * 5 * 5) throw Corrupt{};
        m_literalContext = value % 9;
        m_literalPosition = value / 9 % 5;
        m_positionMask = (1u << (value / 45)) - 1;
        if (m_literalContext + m_literalPosition > 4) throw Corrupt{};
    }
    void Reset() {
        static_assert(sizeof(Model) % sizeof(Bit) == 0);
        std::fill_n(reinterpret_cast<Bit*>(&m_model), sizeof(Model) / sizeof(Bit), kEven);
        m_state = 0;
        m_distance = {};
    }
    void Chunk(RangeDecoder in, std::size_t unpacked) {
        const std::size_t begin = m_out.size(), end = begin + unpacked;
        m_out.resize(end);
        std::uint8_t* const base = m_out.data() + m_dictionary;  // positions count from the dictionary's start
        std::size_t at = begin - m_dictionary;
        const std::size_t last = end - m_dictionary;
        Model& m = m_model;
        while (at < last) {
            const unsigned position = static_cast<unsigned>(at) & m_positionMask;
            if (!in.Decode(m.match[m_state][position])) {
                Literal(in, base, at++);
                continue;
            }
            unsigned length = 0;
            if (!in.Decode(m.repeat[m_state])) {
                length = m.length.Decode(in, position);
                m_distance = {Distance(in, length), m_distance[0], m_distance[1], m_distance[2]};
                m_state = m_state < 7 ? 7 : 10;
            } else if (!in.Decode(m.repeat0[m_state])) {
                if (!in.Decode(m.repeat0Long[m_state][position])) {
                    m_state = m_state < 7 ? 9 : 11;
                    length = 1;
                }
            } else {
                std::size_t which = 1;
                if (in.Decode(m.repeat1[m_state])) which = 2 + in.Decode(m.repeat2[m_state]);
                std::rotate(
                    m_distance.begin(), m_distance.begin() + static_cast<std::ptrdiff_t>(which), m_distance.begin() + static_cast<std::ptrdiff_t>(which) + 1);
            }
            if (!length) {
                length = m.repeatLength.Decode(in, position);
                m_state = m_state < 7 ? 8 : 11;
            }
            const std::size_t back = static_cast<std::size_t>(m_distance[0]) + 1;
            if (back > at || length > last - at) throw Corrupt{};
            if (back >= length) std::memcpy(base + at, base + at - back, length);
            else for (unsigned i = 0; i < length; ++i) base[at + i] = base[at + i - back];
            at += length;
        }
    }
    void Literal(RangeDecoder& in, std::uint8_t* base, std::size_t at) {
        const unsigned previous = at ? base[at - 1] : 0;
        const unsigned context = ((static_cast<unsigned>(at) & ((1u << m_literalPosition) - 1)) << m_literalContext) + (previous >> (8 - m_literalContext));
        Bit* const bits = m_model.literal + 0x300 * static_cast<std::size_t>(context);
        unsigned symbol = 1;
        if (m_state >= 7) {  // after a match: guided by the byte the match would have gone on with
            const std::size_t back = static_cast<std::size_t>(m_distance[0]) + 1;
            if (back > at) throw Corrupt{};
            unsigned match = base[at - back];
            while (symbol < 0x100) {
                const unsigned expected = match >> 7 & 1;
                match <<= 1;
                const unsigned bit = in.Decode(bits[((1 + expected) << 8) + symbol]);
                symbol = symbol << 1 | bit;
                if (bit != expected) break;
            }
        }
        while (symbol < 0x100) symbol = symbol << 1 | in.Decode(bits[symbol]);
        base[at] = static_cast<std::uint8_t>(symbol);
        m_state = m_state < 4 ? 0 : m_state < 10 ? m_state - 3 : m_state - 6;
    }
    std::uint32_t Distance(RangeDecoder& in, unsigned length) {
        const unsigned slot = in.Tree(m_model.slot[std::min(length - 2, 3u)], 6);
        if (slot < 4) return slot;
        const int bits = static_cast<int>(slot >> 1) - 1;
        const std::uint32_t distance = (2 | (slot & 1)) << bits;
        if (slot < 14) return distance + in.ReverseTree(m_model.distance + distance - slot, bits);
        return distance + (in.Direct(bits - 4) << 4) + in.ReverseTree(m_model.align, 4);
    }

    std::vector<std::uint8_t>& m_out;
    const std::size_t m_begin, m_limit;
    std::size_t m_dictionary = 0;
    unsigned m_state = 0, m_literalContext = 0, m_literalPosition = 0, m_positionMask = 0;
    std::array<std::uint32_t, 4> m_distance{};
    Model m_model{};
};

}  // namespace

Result<> DecompressXz(std::span<const std::uint8_t> data, std::vector<std::uint8_t>& out, std::size_t limit) try {
    static constexpr std::uint8_t kMagic[]{0xFD, '7', 'z', 'X', 'Z', 0};
    static constexpr std::size_t kCheckSizes[]{0, 4, 4, 4, 8, 8, 8, 16, 16, 16, 32, 32, 32, 64, 64, 64};
    Input in(data);
    if (!std::ranges::equal(in.Take(sizeof kMagic), kMagic) || in.Byte() != 0) throw Corrupt{};
    const std::uint8_t check = in.Byte();
    if (check > 15) throw Corrupt{};
    in.Take(4);  // CRC-32 of the flags. The checks are not computed: Apple's chunk list covers every byte.
    const auto decoder = std::make_unique<Decoder>(out, limit);
    while (const std::uint8_t size = in.Byte()) {  // 0: the index after the last block
        Input header(in.Take(static_cast<std::size_t>(size) * 4 + 3));
        const std::uint8_t flags = header.Byte();
        if (flags & 0x3F) throw Corrupt{};  // one filter
        if (flags & 0x40) header.Number();
        if (flags & 0x80) header.Number();
        if (header.Number() != 0x21 || header.Number() != 1) throw Corrupt{};  // and that is LZMA2
        const std::size_t begin = in.at();
        decoder->Lzma2(in);
        in.Take((4 - (in.at() - begin) % 4) % 4 + kCheckSizes[check]);
    }
    return {};
} catch (const Corrupt&) {
    return Fail(Text::Get(IDS_ERR_XZ));
}

}  // namespace WM::Image
