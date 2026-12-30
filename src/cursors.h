// Several cursors: the same word selected in more places than one, and what's typed put in
// all of them, each letter as one change that one undo takes back.
#pragma once

#include "edit_ops.h"

#include <algorithm>
#include <cctype>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace code {

struct Span {
    size_t anchor = 0, caret = 0;
    [[nodiscard]] size_t from() const { return std::min(anchor, caret); }
    [[nodiscard]] size_t to() const { return std::max(anchor, caret); }
    bool operator==(const Span&) const = default;
};

[[nodiscard]] inline bool inWord(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || static_cast<unsigned char>(c) >= 0x80; }

// The word the caret is in, or beside; empty if there's none.
[[nodiscard]] inline Span wordAt(std::string_view t, size_t at) {
    at = std::min(at, t.size());
    size_t from = at, to = at;
    while (from > 0 && inWord(t[from - 1])) --from;
    while (to < t.size() && inWord(t[to])) ++to;
    return {from, to};
}

// The next place after the last one of `have` that has the same text and isn't one of them,
// going on from the top at the end. `whole`: only where it's a word by itself.
[[nodiscard]] inline std::optional<Span> nextSame(std::string_view t, const std::vector<Span>& have, bool whole) {
    if (have.empty() || have.back().from() == have.back().to() || have.back().to() > t.size()) return std::nullopt;
    const Span last = have.back();
    const std::string_view word = t.substr(last.from(), last.to() - last.from());
    const auto fits = [&](size_t at) {
        const size_t end = at + word.size();
        if (whole && ((at > 0 && inWord(t[at - 1])) || (end < t.size() && inWord(t[end])))) return false;
        return std::none_of(have.begin(), have.end(), [&](const Span& s) { return at < s.to() && end > s.from(); });
    };
    for (size_t at = t.find(word, last.to()); at != npos; at = t.find(word, at + 1))
        if (fits(at)) return Span{at, at + word.size()};
    for (size_t at = t.find(word); at != npos && at < last.from(); at = t.find(word, at + 1))
        if (fits(at)) return Span{at, at + word.size()};
    return std::nullopt;
}

// One letter typed at every cursor ('\n' Return, with the line's indent; '\b' Backspace):
// [begin, end) becomes `put`, and `spans` are where the cursors are then, in the order they had.
// `before`: where the letter that ends at a place begins (the editor's own rule: a family of four
// is one letter).
struct TypedAll {
    size_t begin = 0, end = 0;
    std::string put;
    std::vector<Span> spans;
};
[[nodiscard]] inline size_t oneBefore(std::string_view t, size_t at) {
    do --at; while (at > 0 && (static_cast<unsigned char>(t[at]) & 0xC0) == 0x80);
    return at;
}
[[nodiscard]] inline TypedAll typedAll(std::string_view t, const std::vector<Span>& spans, char32_t c, size_t (*before)(std::string_view, size_t) = oneBefore) {
    std::vector<size_t> order(spans.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return spans[a].from() < spans[b].from(); });
    std::string letter;                               // as UTF-8
    if (c < 0x80) letter = static_cast<char>(c);
    else if (c < 0x800) letter = {static_cast<char>(0xC0 | c >> 6), static_cast<char>(0x80 | (c & 63))};
    else if (c < 0x10000) letter = {static_cast<char>(0xE0 | c >> 12), static_cast<char>(0x80 | (c >> 6 & 63)), static_cast<char>(0x80 | (c & 63))};
    else letter = {static_cast<char>(0xF0 | c >> 18), static_cast<char>(0x80 | (c >> 12 & 63)), static_cast<char>(0x80 | (c >> 6 & 63)), static_cast<char>(0x80 | (c & 63))};

    TypedAll out;
    out.spans.resize(spans.size());
    size_t done = npos;                               // of `t`, up to here
    for (const size_t i : order) {
        size_t from = std::min(spans[i].from(), t.size());
        const size_t to = std::min(spans[i].to(), t.size());
        if (c == U'\b' && from == to && from > 0) from = std::min(before(t, from), from);
        if (done == npos) out.begin = done = from;
        from = std::max(from, done);                  // (two of them beside each other)
        out.put += t.substr(done, from - done);
        if (c == U'\n') {
            const size_t line = lineStart(t, from);
            const size_t text = std::min(t.find_first_not_of(" \t", line), t.size());
            out.put += '\n';
            out.put += t.substr(line, std::min(text, from) - line);
        } else if (c != U'\b') {
            out.put += letter;
        }
        done = std::max(to, from);
        out.spans[i].anchor = out.spans[i].caret = out.begin + out.put.size();
    }
    out.end = done == npos ? 0 : done;
    return out;
}

}  // namespace code
