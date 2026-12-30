// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "image/PropertyList.h"
#include "support/Common.h"
#include <algorithm>
#include <cstring>

namespace WM::Image {
namespace {

struct Strange {};  // thrown inside this file only

// "bplist00", the objects, the table of their places, and at the end how all that is counted.
class Binary {
public:
    explicit Binary(std::span<const std::uint8_t> list) : m_list(list) {
        if (list.size() < 40) throw Strange{};
        const std::size_t tail = list.size() - 32;
        m_place = list[tail + 6];
        m_name = list[tail + 7];
        m_count = Number(tail + 8, 8);
        m_top = Number(tail + 16, 8);
        m_table = Number(tail + 24, 8);
        if (!m_place || m_place > 8 || !m_name || m_name > 8 || m_table > list.size() || m_count > (list.size() - m_table) / m_place) throw Strange{};
    }
    std::string Under(std::string_view key) const {
        std::size_t at = Place(m_top);
        if (Byte(at) >> 4 != 0xD) return {};
        const std::uint64_t count = Count(at);
        if (count > m_list.size() / 2) throw Strange{};
        for (std::uint64_t i = 0; i < count; ++i)
            if (Text(Number(at + i * m_name, m_name)) == key) return Text(Number(at + (count + i) * m_name, m_name));
        return {};
    }

private:
    std::uint8_t Byte(std::uint64_t at) const { return at < m_list.size() ? m_list[static_cast<std::size_t>(at)] : throw Strange{}; }
    std::uint64_t Number(std::uint64_t at, std::size_t size) const {
        std::uint64_t value = 0;
        for (std::size_t i = 0; i < size; ++i) value = value << 8 | Byte(at + i);
        return value;
    }
    std::uint64_t Place(std::uint64_t object) const { return object < m_count ? Number(m_table + object * m_place, m_place) : throw Strange{}; }
    // What stands in the first byte, or behind it; `at` goes on to the contents.
    std::uint64_t Count(std::uint64_t& at) const {
        const std::uint8_t few = Byte(at++) & 15;
        if (few != 15) return few;
        const std::size_t size = std::size_t{1} << (Byte(at++) & 3);
        const std::uint64_t count = Number(at, size);
        at += size;
        return count;
    }
    std::string Text(std::uint64_t object) const {
        std::uint64_t at = Place(object);
        const std::uint8_t kind = Byte(at) >> 4;
        if (kind != 5 && kind != 6) return {};
        const std::uint64_t count = Count(at);
        if (count > m_list.size()) throw Strange{};
        std::wstring text;
        for (std::uint64_t i = 0; i < count; ++i) text.push_back(static_cast<wchar_t>(kind == 5 ? Byte(at + i) : Number(at + 2 * i, 2)));
        return ToUtf8(text);
    }

    std::span<const std::uint8_t> m_list;
    std::size_t m_place = 0, m_name = 0;
    std::uint64_t m_count = 0, m_top = 0, m_table = 0;
};

// The names wanted here have none of the characters that XML writes in another way.
std::string FromXml(std::string_view text, std::string_view key) {
    const std::string wanted = "<key>" + std::string(key) + "</key>";
    std::size_t at = text.find(wanted);
    if (at == text.npos) return {};
    at = text.find_first_not_of(" \t\r\n", at + wanted.size());
    constexpr std::string_view kOpen = "<string>";
    if (at == text.npos || !text.substr(at).starts_with(kOpen)) return {};
    at += kOpen.size();
    const std::size_t end = text.find('<', at);
    return end == text.npos ? std::string() : std::string(text.substr(at, end - at));
}

}  // namespace

std::string TextUnder(std::span<const std::uint8_t> list, std::string_view key) {
    if (list.size() < 8 || std::memcmp(list.data(), "bplist00", 8) != 0) return FromXml({reinterpret_cast<const char*>(list.data()), list.size()}, key);
    try {
        return Binary(list).Under(key);
    } catch (const Strange&) {
        return {};
    }
}

}  // namespace WM::Image
