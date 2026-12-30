// WSmacOS © 2026 Marek Wesołowski - wesmar
// The format as Apple's own open source describes it: blocks of literals and matches, whose numbers are written with tables of
// states (a finite state entropy coder) and are read from the end to the beginning.
#include "image/Lzfse.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cstring>

namespace WM::Image {
namespace {

using View = std::span<const std::uint8_t>;
using Bytes = std::vector<std::uint8_t>;

struct Corrupt {};  // thrown inside this file only

constexpr std::uint32_t kStop = 0x24787662, kPlain = 0x2D787662, kTables = 0x31787662, kPacked = 0x32787662,
                        kSmall = 0x6E787662;  // "bvx$", "bvx-", "bvx1", "bvx2", "bvxn"
constexpr std::size_t kLengths = 20, kDistances = 64, kLetters = 256, kAll = 2 * kLengths + kDistances + kLetters;
constexpr std::uint32_t kLengthStates = 64, kDistanceStates = 256, kLetterStates = 1024;
constexpr std::size_t kMostLiterals = 40000;  // of a block

template <class T>
T At(View data, std::size_t at) {
    if (at > data.size() || data.size() - at < sizeof(T)) throw Corrupt{};
    T value;
    std::memcpy(&value, data.data() + at, sizeof value);
    return value;
}

View Part(View data, std::size_t at, std::size_t size) {
    if (at > data.size() || data.size() - at < size) throw Corrupt{};
    return data.subspan(at, size);
}

class Output {
public:
    Output(Bytes& bytes, std::size_t limit) : m_bytes(bytes), m_begin(bytes.size()), m_limit(limit) {}
    [[nodiscard]] std::size_t size() const { return m_bytes.size() - m_begin; }
    void Add(View data) {
        Room(data.size());
        m_bytes.insert(m_bytes.end(), data.begin(), data.end());
    }
    void Repeat(std::size_t distance, std::size_t count) {
        if (!distance || distance > size()) throw Corrupt{};
        Room(count);
        const std::size_t at = m_bytes.size();
        m_bytes.resize(at + count);
        std::uint8_t* const to = m_bytes.data() + at;
        if (distance >= count) std::memcpy(to, to - distance, count);
        else for (std::size_t i = 0; i < count; ++i) to[i] = to[i - distance];  // it repeats itself
    }

private:
    void Room(std::size_t count) const {
        if (count > m_limit - size()) throw Corrupt{};
    }
    Bytes& m_bytes;
    std::size_t m_begin, m_limit;
};

// Bits from the end of the data to its beginning.
class Bits {
public:
    Bits(View data, std::int32_t spare) : m_data(data), m_at(data.size()) {
        if (spare > 0 || spare < -7) throw Corrupt{};
        Fill();
        if (m_count < static_cast<unsigned>(-spare)) throw Corrupt{};
        m_count -= static_cast<unsigned>(-spare);
    }
    void Fill() {
        while (m_count <= 56 && m_at) {
            m_bits = m_bits << 8 | m_data[--m_at];
            m_count += 8;
        }
    }
    std::uint32_t Take(unsigned count) {
        if (!count) return 0;
        if (count > m_count) throw Corrupt{};
        m_count -= count;
        return static_cast<std::uint32_t>(m_bits >> m_count & ((1ull << count) - 1));
    }

private:
    View m_data;
    std::size_t m_at;
    std::uint64_t m_bits = 0;
    unsigned m_count = 0;
};

struct State {
    std::uint8_t bits = 0, extra = 0;  // of the next state; of the value
    std::int16_t next = 0;
    std::uint32_t value = 0;
};

// `extra` and `base`: of a symbol; without them it is its own value.
std::vector<State> MakeStates(
    std::span<const std::uint16_t> frequencies, std::uint32_t count, std::span<const std::uint8_t> extra = {}, std::span<const std::uint32_t> base = {}) {
    std::vector<State> states;
    states.reserve(count);
    for (std::size_t symbol = 0; symbol < frequencies.size(); ++symbol) {
        const std::uint32_t frequency = frequencies[symbol];
        if (!frequency) continue;
        if (frequency > count - states.size()) throw Corrupt{};
        const int more = std::countl_zero(frequency) - std::countl_zero(count);
        const std::uint32_t border = ((2 * count) >> more) - frequency;
        for (std::uint32_t i = 0; i < frequency; ++i) {
            State state{.value = base.empty() ? static_cast<std::uint32_t>(symbol) : base[symbol]};
            state.extra = extra.empty() ? std::uint8_t{0} : extra[symbol];
            state.bits = static_cast<std::uint8_t>(i < border ? more : more - 1);
            state.next = static_cast<std::int16_t>(i < border ? ((frequency + i) << more) - count : (i - border) << (more - 1));
            states.push_back(state);
        }
    }
    states.resize(count);  // the ones that no symbol has are not used by a sound stream
    return states;
}

std::uint32_t Next(const std::vector<State>& states, std::uint32_t& at, Bits& bits) {
    const State& state = states[at];
    at = static_cast<std::uint32_t>(state.next) + bits.Take(state.bits);
    if (at >= states.size()) throw Corrupt{};
    return state.value + bits.Take(state.extra);
}

template <std::size_t N>
constexpr std::array<std::uint32_t, N> Bases(const std::array<std::uint8_t, N>& extra) {
    std::array<std::uint32_t, N> bases{};
    for (std::size_t i = 1; i < N; ++i) bases[i] = bases[i - 1] + (1u << extra[i - 1]);
    return bases;
}
constexpr std::array<std::uint8_t, kLengths> kLiteralExtra{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 3, 5, 8},
    kMatchExtra{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 3, 5, 8, 11};
constexpr auto kDistanceExtra = [] {
    std::array<std::uint8_t, kDistances> extra{};
    for (std::size_t i = 0; i < kDistances; ++i) extra[i] = static_cast<std::uint8_t>(i / 4);
    return extra;
}();
constexpr auto kLiteralBase = Bases(kLiteralExtra), kMatchBase = Bases(kMatchExtra);
constexpr auto kDistanceBase = Bases(kDistanceExtra);

struct Head {
    std::uint32_t literals = 0, matches = 0, literalBytes = 0, matchBytes = 0;
    std::int32_t literalSpare = 0, matchSpare = 0;
    std::array<std::uint32_t, 4> literalStates{};
    std::uint32_t lengthState = 0, matchState = 0, distanceState = 0;
    std::array<std::uint16_t, kAll> frequencies{};
    std::size_t size = 0;
};

Head ReadHead(View block, bool packed) {
    Head head;
    if (!packed) {
        head.literals = At<std::uint32_t>(block, 12);
        head.matches = At<std::uint32_t>(block, 16);
        head.literalBytes = At<std::uint32_t>(block, 20);
        head.matchBytes = At<std::uint32_t>(block, 24);
        head.literalSpare = At<std::int32_t>(block, 28);
        head.matchSpare = At<std::int32_t>(block, 40);
        for (std::size_t i = 0; i < 4; ++i) head.literalStates[i] = At<std::uint16_t>(block, 32 + 2 * i);
        head.lengthState = At<std::uint16_t>(block, 44);
        head.matchState = At<std::uint16_t>(block, 46);
        head.distanceState = At<std::uint16_t>(block, 48);
        for (std::size_t i = 0; i < kAll; ++i) head.frequencies[i] = At<std::uint16_t>(block, 50 + 2 * i);
        head.size = 772;  // with two bytes that fill it up
        return head;
    }
    const std::array fields{At<std::uint64_t>(block, 8), At<std::uint64_t>(block, 16), At<std::uint64_t>(block, 24)};
    const auto field = [&](std::size_t which, unsigned at, unsigned bits) { return static_cast<std::uint32_t>(fields[which] >> at & ((1ull << bits) - 1)); };
    head.literals = field(0, 0, 20);
    head.literalBytes = field(0, 20, 20);
    head.matches = field(0, 40, 20);
    head.literalSpare = static_cast<std::int32_t>(field(0, 60, 3)) - 7;
    for (unsigned i = 0; i < 4; ++i) head.literalStates[i] = field(1, 10 * i, 10);
    head.matchBytes = field(1, 40, 20);
    head.matchSpare = static_cast<std::int32_t>(field(1, 60, 3)) - 7;
    head.size = field(2, 0, 32);
    head.lengthState = field(2, 32, 10);
    head.matchState = field(2, 42, 10);
    head.distanceState = field(2, 52, 10);
    // The frequencies: the small ones, which are many, in two to eight bits, the others in fourteen.
    constexpr std::uint8_t kBits[]{2, 3, 2, 5, 2, 3, 2, 8, 2, 3, 2, 5, 2, 3, 2, 14, 2, 3, 2, 5, 2, 3, 2, 8, 2, 3, 2, 5, 2, 3, 2, 14};
    constexpr std::uint8_t kValues[]{0, 2, 1, 4, 0, 3, 1, 0, 0, 2, 1, 5, 0, 3, 1, 0, 0, 2, 1, 6, 0, 3, 1, 0, 0, 2, 1, 7, 0, 3, 1, 0};
    constexpr std::size_t kFixed = 32;
    if (head.size < kFixed) throw Corrupt{};
    const View rest = Part(block, kFixed, head.size - kFixed);
    if (rest.empty()) return head;  // no tables: nothing but zeros
    std::uint64_t bits = 0;
    unsigned count = 0;
    std::size_t at = 0;
    for (std::uint16_t& frequency : head.frequencies) {
        while (count < 32 && at < rest.size()) {
            bits |= static_cast<std::uint64_t>(rest[at++]) << count;
            count += 8;
        }
        const auto low = static_cast<std::size_t>(bits & 31);
        const unsigned size = kBits[low];
        if (size > count) throw Corrupt{};
        frequency = static_cast<std::uint16_t>(size == 8 ? 8 + (bits >> 4 & 0xF) : size == 14 ? 24 + (bits >> 4 & 0x3FF) : kValues[low]);
        bits >>= size;
        count -= size;
    }
    return head;
}

// Returns the size of the block.
std::size_t Block(View block, bool packed, Output& out) {
    const std::uint32_t expected = At<std::uint32_t>(block, 4);
    const Head head = ReadHead(block, packed);
    if (head.literals > kMostLiterals || head.literals % 4) throw Corrupt{};
    const View literalBytes = Part(block, head.size, head.literalBytes), matchBytes = Part(block, head.size + head.literalBytes, head.matchBytes);
    const std::span all(head.frequencies);
    const auto lengths = MakeStates(all.first(kLengths), kLengthStates, kLiteralExtra, kLiteralBase),
               matches = MakeStates(all.subspan(kLengths, kLengths), kLengthStates, kMatchExtra, kMatchBase),
               distances = MakeStates(all.subspan(2 * kLengths, kDistances), kDistanceStates, kDistanceExtra, kDistanceBase),
               letters = MakeStates(all.last(kLetters), kLetterStates);

    Bytes literals(head.literals);
    auto states = head.literalStates;
    if (std::ranges::any_of(states, [](std::uint32_t state) { return state >= kLetterStates; }) || head.lengthState >= kLengthStates ||
        head.matchState >= kLengthStates || head.distanceState >= kDistanceStates)
        throw Corrupt{};
    if (head.literals) {
        Bits bits(literalBytes, head.literalSpare);
        for (std::size_t i = 0; i < literals.size(); ++i) {
            if (i % 4 == 0) bits.Fill();
            literals[i] = static_cast<std::uint8_t>(Next(letters, states[i % 4], bits));
        }
    }
    const std::size_t begin = out.size();
    std::uint32_t lengthState = head.lengthState, matchState = head.matchState, distanceState = head.distanceState, distance = 0;
    std::size_t used = 0;
    if (head.matches) {
        Bits bits(matchBytes, head.matchSpare);
        for (std::uint32_t i = 0; i < head.matches; ++i) {
            bits.Fill();
            const std::uint32_t length = Next(lengths, lengthState, bits), match = Next(matches, matchState, bits);
            if (const std::uint32_t other = Next(distances, distanceState, bits)) distance = other;
            out.Add(Part(literals, used, length));
            used += length;
            if (match) out.Repeat(distance, match);
        }
    }
    if (out.size() - begin != expected) throw Corrupt{};
    return head.size + head.literalBytes + head.matchBytes;
}

// The small sister: one byte says how many literals follow and what is repeated after them.
void Small(View in, Output& out) {
    std::size_t at = 0, distance = 0;
    const auto byte = [&]() -> std::size_t { return at < in.size() ? in[at++] : throw Corrupt{}; };
    const auto copy = [&](std::size_t literals, std::size_t match) {
        out.Add(Part(in, at, literals));
        at += literals;
        if (match) out.Repeat(distance, match);
    };
    for (;;) {
        const std::size_t code = byte(), low = code & 7, high = code >> 4;
        if (high == 0xF) copy(0, code & 0xF ? code & 0xF : byte() + 16);
        else if (high == 0xE) copy(code & 0xF ? code & 0xF : byte() + 16, 0);
        else if (high == 0xA || high == 0xB) {
            const std::size_t more = byte() | byte() << 8;
            distance = more >> 2;
            copy(code >> 3 & 3, (low << 2 | (more & 3)) + 3);
        } else if (high == 7 || high == 0xD) throw Corrupt{};
        else {
            const std::size_t literals = code >> 6, match = (code >> 3 & 7) + 3;
            if (low == 6 && !literals) {
                if (code == 0x06) return;  // the end
                if (code != 0x0E && code != 0x16) throw Corrupt{};
                continue;
            }
            if (low == 7) {
                distance = byte();
                distance |= byte() << 8;
            } else if (low != 6) distance = low << 8 | byte();
            copy(literals, match);
        }
    }
}

}  // namespace

bool DecompressLzfse(View data, Bytes& out, std::size_t limit) {
    try {
        Output to(out, limit);
        for (std::size_t at = 0;;) {
            const View block = data.subspan(at);
            const auto kind = At<std::uint32_t>(block, 0);
            if (kind == kStop) return true;
            if (kind == kPlain) {
                const std::size_t size = At<std::uint32_t>(block, 4);
                to.Add(Part(block, 8, size));
                at += 8 + size;
            } else if (kind == kSmall) {
                const std::size_t before = to.size(), expected = At<std::uint32_t>(block, 4), size = At<std::uint32_t>(block, 8);
                Small(Part(block, 12, size), to);
                if (to.size() - before != expected) return false;
                at += 12 + size;
            } else if (kind == kTables || kind == kPacked) {
                at += Block(block, kind == kPacked, to);
            } else return false;
        }
    } catch (const Corrupt&) {
        return false;
    }
}

}  // namespace WM::Image
