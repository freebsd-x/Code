// What a code editor does to text beyond typing: the next line's indent, a bracket's
// partner, lines commented and moved. On plain strings, so the editing field needn't know.
#pragma once

#include <algorithm>
#include <string>
#include <string_view>
#include <utility>

namespace code {

inline constexpr size_t npos = std::string::npos;

[[nodiscard]] inline size_t lineStart(std::string_view t, size_t at) {
    at = std::min(at, t.size());
    const size_t nl = at == 0 ? npos : t.rfind('\n', at - 1);
    return nl == npos ? 0 : nl + 1;
}
[[nodiscard]] inline size_t lineEnd(std::string_view t, size_t at) {
    const size_t nl = t.find('\n', std::min(at, t.size()));
    return nl == npos ? t.size() : nl;
}

// What begins a comment to the line's end in a file of this name: "//", "#", or "" (none known).
[[nodiscard]] inline std::string_view commentMark(std::string_view file_name) {
    const size_t dot = file_name.rfind('.');
    const std::string_view ext = dot == npos ? file_name.substr(file_name.rfind('/') == npos ? 0 : file_name.rfind('/') + 1) : file_name.substr(dot + 1);
    for (const std::string_view e : {"c", "h", "cc", "cpp", "cxx", "hh", "hpp", "m", "mm", "js", "mjs", "ts", "rs", "go", "java", "css", "frag", "vert", "glsl"})
        if (ext == e) return "//";
    for (const std::string_view e : {"py", "sh", "zsh", "bash", "build", "toml", "yaml", "yml", "conf", "mk", "Makefile", "meson.build", "rb", "pl", "cmake"})
        if (ext == e) return "#";
    return "";
}

// What Enter puts at the new line's start with the caret at `caret`: the line's own indent,
// and one step more after an opening bracket or (Python, meson) a colon.
[[nodiscard]] inline std::string indentAfter(std::string_view t, size_t caret, std::string_view step = "    ") {
    caret = std::min(caret, t.size());
    const size_t start = lineStart(t, caret);
    size_t end = start;
    while (end < caret && (t[end] == ' ' || t[end] == '\t')) ++end;
    std::string indent(t.substr(start, end - start));
    size_t last = caret;
    while (last > end && (t[last - 1] == ' ' || t[last - 1] == '\t')) --last;
    if (last > end) {
        const char c = t[last - 1];
        if (c == '{' || c == '(' || c == '[' || c == ':') indent += step;
    }
    return indent;
}

// The bracket that closes one typed, or 0: typed for the user after theirs.
[[nodiscard]] constexpr char closerOf(char opener) {
    return opener == '(' ? ')' : opener == '[' ? ']' : opener == '{' ? '}' : opener == '"' ? '"' : opener == '\'' ? '\'' : 0;
}

// Where the partner of the bracket at `at` is, or npos: brackets inside "…" and '…' on the
// way aren't counted.
[[nodiscard]] inline size_t partnerOf(std::string_view t, size_t at) {
    if (at >= t.size()) return npos;
    const char c = t[at];
    const std::string_view open = "([{", close = ")]}";
    const size_t o = open.find(c), cl = close.find(c);
    if (o == npos && cl == npos) return npos;
    const bool forward = o != npos;
    const char partner = forward ? close[o] : open[cl];
    int depth = 0;
    char quote = 0;
    for (size_t i = at;; forward ? ++i : --i) {
        const char ch = t[i];
        if (quote) {
            if (ch == quote && !(i > 0 && t[i - 1] == '\\')) quote = 0;
        } else if (ch == '"' || ch == '\'') {
            if (ch == '\'' && i > 0 && i + 1 < t.size() && std::isalnum(static_cast<unsigned char>(t[i - 1])) && std::isalnum(static_cast<unsigned char>(t[i + 1]))) {
                // (1'000, don't: not a quote)
            } else {
                quote = ch;
            }
        } else if (ch == c) {
            ++depth;
        } else if (ch == partner && --depth == 0) {
            return i;
        }
        if (ch == '\n') quote = 0;                     // a quote never runs past its line here
        if (forward ? i + 1 >= t.size() : i == 0) break;
    }
    return npos;
}

// A change to the text: what it is afterwards, and what's selected then.
struct Changed {
    std::string text;
    size_t from = 0, to = 0;
};

// The lines the selection touches get `mark` at their indent, or lose it if they all have it.
// Afterwards those lines are selected; a caret alone stays in its place in the text.
[[nodiscard]] inline Changed toggleComment(std::string_view t, size_t from, size_t to, std::string_view mark) {
    if (mark.empty()) return {std::string(t), from, to};
    if (from > to) std::swap(from, to);
    const size_t first = lineStart(t, from);
    // (a selection ending at a line's very start doesn't take that line)
    const size_t last = lineEnd(t, to > from && to == lineStart(t, to) ? to - 1 : to);
    const auto textAt = [&t](size_t at, size_t end) {
        while (at < end && (t[at] == ' ' || t[at] == '\t')) ++at;
        return at;
    };
    bool all = true, any = false;
    size_t least = npos;                               // the smallest indent among them
    for (size_t at = first; at <= last; at = lineEnd(t, at) + 1) {
        const size_t end = lineEnd(t, at), text_at = textAt(at, end);
        if (text_at == end) continue;                  // an empty line doesn't count
        any = true;
        least = std::min(least, text_at - at);
        if (t.substr(text_at, mark.size()) != mark) all = false;
    }
    if (!any) return {std::string(t), from, to};
    std::string out(t.substr(0, first));
    size_t caret = from;
    for (size_t at = first; at <= last; at = lineEnd(t, at) + 1) {
        const size_t end = lineEnd(t, at), text_at = textAt(at, end);
        const size_t grown_before = out.size() - at;   // (wraps when shorter; added back the same way)
        if (text_at == end) {
            out += t.substr(at, end - at);
        } else if (all) {
            size_t drop = mark.size();
            if (t.substr(text_at + drop, 1) == " ") ++drop;
            out += t.substr(at, text_at - at);
            out += t.substr(text_at + drop, end - text_at - drop);
            if (from >= text_at && from <= end) caret = std::max(text_at, from - std::min(drop, from - text_at)) + grown_before;
        } else {
            out += t.substr(at, least);
            out += mark;
            out += ' ';
            out += t.substr(at + least, end - at - least);
            if (from >= at + least && from <= end) caret = from + mark.size() + 1 + grown_before;
        }
        if (from >= at && from <= end && (text_at == end || (all ? from < text_at : from < at + least))) caret = from + grown_before;
        if (end < last) out += '\n';
    }
    const size_t block_end = out.size();
    out += t.substr(last);
    if (from == to) return {std::move(out), caret, caret};
    return {std::move(out), first, block_end};
}

// The lines the selection touches change places with the line above or below them.
[[nodiscard]] inline Changed moveLines(std::string_view t, size_t from, size_t to, bool down) {
    if (from > to) std::swap(from, to);
    const size_t first = lineStart(t, from);
    const size_t last = lineEnd(t, to > from && to == lineStart(t, to) ? to - 1 : to);
    const std::string_view block = t.substr(first, last - first);
    if (down) {
        if (last >= t.size()) return {std::string(t), from, to};
        const size_t next_end = lineEnd(t, last + 1);
        const std::string_view next = t.substr(last + 1, next_end - last - 1);
        std::string out(t.substr(0, first));
        out += next, out += '\n', out += block, out += t.substr(next_end);
        return {std::move(out), from + next.size() + 1, to + next.size() + 1};
    }
    if (first == 0) return {std::string(t), from, to};
    const size_t prev_start = lineStart(t, first - 1);
    const std::string_view prev = t.substr(prev_start, first - 1 - prev_start);
    std::string out(t.substr(0, prev_start));
    out += block, out += '\n', out += prev, out += t.substr(last);
    return {std::move(out), from - prev.size() - 1, to - prev.size() - 1};
}

}  // namespace code
