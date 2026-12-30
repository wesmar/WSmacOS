// WSmacOS © 2026 Marek Wesołowski - wesmar
#include "support/Plist.h"
#include <algorithm>
#include <optional>

namespace WM {
namespace {

constexpr int kDeepest = 64;

class Reader {
public:
    explicit Reader(std::string_view xml) : m_left(xml) {}

    // The value that begins with this tag.
    Plist Value(std::string_view tag, int depth) {
        Plist value;
        if (tag.empty() || tag.ends_with('/') || depth > kDeepest) return value;  // <true/>, <dict/>
        if (tag != "dict" && tag != "array" && !tag.starts_with("plist")) {
            value.text = Text();
            (void)Tag();
            return value;
        }
        std::string key;
        while (const auto next = Tag()) {
            if (next->starts_with('/')) break;
            if (*next == "key") {
                key = Text();
                (void)Tag();
            } else {
                value.items.emplace_back(std::exchange(key, {}), Value(*next, depth + 1));
            }
        }
        return value;
    }

    // The next tag, without its brackets; comments and declarations are passed over.
    std::optional<std::string_view> Tag() {
        for (;;) {
            const std::size_t from = m_left.find('<');
            if (from == m_left.npos) break;
            m_left.remove_prefix(from + 1);
            const bool comment = m_left.starts_with("!--");
            const std::size_t to = m_left.find(comment ? "-->" : ">");
            if (to == m_left.npos) break;
            const std::string_view tag = m_left.substr(0, to);
            m_left.remove_prefix(to + (comment ? 3 : 1));
            if (!comment && !tag.starts_with('!') && !tag.starts_with('?')) return tag;
        }
        m_left = {};
        return std::nullopt;
    }

private:
    std::string Text() {
        const std::string_view raw = m_left.substr(0, std::min(m_left.find('<'), m_left.size()));
        m_left.remove_prefix(raw.size());
        std::string text;
        text.reserve(raw.size());
        for (std::size_t i = 0; i < raw.size(); ++i) {
            constexpr std::pair<std::string_view, char> kEscapes[]{{"&amp;", '&'}, {"&lt;", '<'}, {"&gt;", '>'}, {"&quot;", '"'}, {"&apos;", '\''}};
            const auto escape = raw[i] == '&' ? std::ranges::find_if(kEscapes, [&](const auto& e) { return raw.substr(i).starts_with(e.first); })
                                              : std::end(kEscapes);
            if (escape == std::end(kEscapes)) text += raw[i];
            else {
                text += escape->second;
                i += escape->first.size() - 1;
            }
        }
        return text;
    }

    std::string_view m_left;
};

}  // namespace

Plist Plist::Parse(std::string_view xml) {
    Reader reader(xml);
    const auto tag = reader.Tag();
    Plist whole = tag ? reader.Value(*tag, 0) : Plist{};
    return whole.items.size() == 1 && whole.items[0].first.empty() ? std::move(whole.items[0].second) : whole;
}

const Plist& Plist::operator[](std::string_view key) const {
    static const Plist kNone;
    const auto found = std::ranges::find(items, key, &std::pair<std::string, Plist>::first);
    return found == items.end() ? kNone : found->second;
}

}  // namespace WM
