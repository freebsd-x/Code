// What a code editor does to text beyond typing: the next line's indent, a bracket's
// partner, lines commented and moved. On plain strings, so the editing field needn't know.
#pragma once

#include <algorithm>
#include <cctype>
#include <optional>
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
    for (const std::string_view e : {"c", "h", "cc", "cpp", "cxx", "hh", "hpp", "m", "mm", "js", "mjs", "ts", "rs", "go", "java", "frag", "vert", "glsl"})
        if (ext == e) return "//";
    for (const std::string_view e : {"py", "sh", "zsh", "bash", "build", "toml", "yaml", "yml", "conf", "mk", "Makefile", "meson.build", "rb", "pl", "cmake"})
        if (ext == e) return "#";
    return "";
}

// The same for a file whose comments have an end too: what begins and what ends one. ("" and "": others.)
struct CommentPair { std::string_view open, close; };
[[nodiscard]] inline CommentPair commentPair(std::string_view file_name) {
    const size_t dot = file_name.rfind('.');
    const std::string_view ext = dot == npos ? std::string_view{} : file_name.substr(dot + 1);
    if (ext == "css") return {"/*", "*/"};
    for (const std::string_view e : {"html", "htm", "xml", "svg", "md"}) if (ext == e) return {"<!--", "-->"};
    return {commentMark(file_name), ""};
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

// The bracket at the caret (before it, else after it) and its partner, in the order they
// stand; npos twice if there's none, or it has no partner.
[[nodiscard]] inline std::pair<size_t, size_t> bracketsAt(std::string_view t, size_t caret) {
    for (const size_t at : {caret - 1, caret}) {               // (0 - 1 is past any text)
        if (at >= t.size()) continue;
        if (const size_t other = partnerOf(t, at); other != npos) return {std::min(at, other), std::max(at, other)};
    }
    return {npos, npos};
}

// One step of indent as this file has it: a tab, or as many spaces as its least indented
// line; in a file without any, what's usual for its name.
[[nodiscard]] inline std::string indentStep(std::string_view t, std::string_view file_name) {
    size_t least = npos, seen = 0;
    for (size_t at = 0; at < t.size() && seen < 200; at = lineEnd(t, at) + 1) {
        if (t[at] == '\t') return "\t";
        const size_t text = std::min(t.find_first_not_of(' ', at), t.size()), spaces = text - at;
        if (spaces < 2 || text == t.size() || t[text] == '\n' || t[text] == '*') continue;   // (" * " is a comment's)
        least = std::min(least, spaces);
        ++seen;
    }
    if (least != npos) return std::string(least <= 8 ? least : 4, ' ');
    const std::string_view name = file_name.substr(file_name.rfind('/') == npos ? 0 : file_name.rfind('/') + 1);
    if (name.ends_with(".go") || name.ends_with(".mk") || name == "Makefile" || name == "GNUmakefile") return "\t";
    if (name.ends_with(".yml") || name.ends_with(".yaml") || name.ends_with(".json") || name == "meson.build") return "  ";
    return "    ";
}

// What typing one letter does in code, where it's more than putting it in: [begin, end) becomes
// `put`, and anchor..caret is selected.
struct Typed {
    size_t begin = 0, end = 0;
    std::string put;
    size_t anchor = 0, caret = 0;
};

// For `c` typed over anchor..caret ('\n' Return, '\b' Backspace); nullopt: as anywhere else.
//  - Return keeps the indent, one step more after an opening bracket or a colon, and puts the
//    closing bracket it stands before on a line of its own.
//  - A bracket or quote gets its closing one, or is put around what's selected; typing the
//    closing one steps over it, and Backspace between the two takes both.
//  - A closing bracket first on its line goes to the indent of the line it closes.
//  - Backspace in a line's indent takes a step of it.
[[nodiscard]] inline std::optional<Typed> typed(std::string_view t, size_t anchor, size_t caret, char c, std::string_view step = "    ") {
    const size_t from = std::min({anchor, caret, t.size()}), to = std::min(std::max(anchor, caret), t.size());
    const char before = from > 0 ? t[from - 1] : '\n', after = to < t.size() ? t[to] : '\n';
    const size_t line = lineStart(t, from);
    const size_t text = std::min(t.find_first_not_of(" \t", line), t.size());      // the line's first letter
    const auto space = [](char ch) { return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r'; };
    const auto closes = [](char ch) { return ch == ')' || ch == ']' || ch == '}'; };
    const auto replaced = [&](size_t begin, std::string put, size_t at) { return Typed{begin, to, std::move(put), begin + at, begin + at}; };

    if (c == '\n') {
        std::string own(t.substr(line, std::min(text, from) - line));
        std::string next = indentAfter(t, from, step);
        const std::string_view said = t.substr(std::min(text, from), from - std::min(text, from));
        if (said.starts_with("//") || said.starts_with("#")) next = own;            // (a comment that ends in a colon)
        if (closes(after) && closerOf(before) == after) {
            const size_t at = 1 + next.size();
            return replaced(from, "\n" + next + "\n" + own, at);
        }
        return replaced(from, "\n" + next, 1 + next.size());
    }
    if (c == '\b') {
        if (from != to || from == 0) return std::nullopt;
        if (closerOf(before) && closerOf(before) == after && to < t.size()) return Typed{from - 1, to + 1, "", from - 1, from - 1};
        if (step != "\t" && text >= from && from - line >= 2 && t.substr(line, from - line).find('\t') == npos) {
            const size_t begin = line + (from - line - 1) / step.size() * step.size();
            return replaced(begin, "", 0);
        }
        return std::nullopt;
    }
    const char closer = closerOf(c);
    const bool quote = closer == c && closer;
    if (from != to) {
        if (!closer) return std::nullopt;
        std::string put(1, c);
        put.append(t.substr(from, to - from)) += closer;
        const size_t inside = from + 1, past = to + 1;
        return Typed{from, to, std::move(put), anchor <= caret ? inside : past, anchor <= caret ? past : inside};
    }
    if (quote || closes(c)) {
        bool over = after == c && to < t.size();
        if (over && !quote) {                          // not if one is wanting on the line: f(g(x|)
            const char opener = c == ')' ? '(' : c == ']' ? '[' : '{';
            const std::string_view all = t.substr(line, lineEnd(t, from) - line);
            over = std::count(all.begin(), all.end(), opener) <= std::count(all.begin(), all.end(), c);
        }
        if (over) return Typed{from, from, "", from + 1, from + 1};
    }
    if (closes(c) && text >= from && from > line) {
        std::string so_far(t.substr(0, from));
        so_far += c;
        const size_t opener = partnerOf(so_far, from);
        if (opener == npos) return std::nullopt;
        const size_t its = lineStart(t, opener);
        std::string put(t.substr(its, std::min(t.find_first_not_of(" \t", its), t.size()) - its));
        put += c;
        const size_t at = put.size();
        return replaced(line, std::move(put), at);
    }
    if (!closer) return std::nullopt;
    if (!space(after) && !closes(after) && after != ',' && after != ';') return std::nullopt;
    if (quote && (before == c || before == '\\' || std::isalnum(static_cast<unsigned char>(before)) || before == '_' || static_cast<unsigned char>(before) >= 0x80)) return std::nullopt;
    return replaced(from, {c, closer}, 1);
}

// A change to the text: what it is afterwards, and what's selected then.
struct Changed {
    std::string text;
    size_t from = 0, to = 0;
};

// The lines the selection touches get `mark` at their indent (and `close` at their end), or lose it if they all have it.
// Afterwards those lines are selected; a caret alone stays in its place in the text.
[[nodiscard]] inline Changed toggleComment(std::string_view t, size_t from, size_t to, std::string_view mark, std::string_view close = {}) {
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
        const std::string_view line = t.substr(text_at, end - text_at);
        if (!line.starts_with(mark) || !line.ends_with(close) || line.size() < mark.size() + close.size()) all = false;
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
            size_t stop = end - close.size();
            if (!close.empty() && stop > text_at + drop && t[stop - 1] == ' ') --stop;
            stop = std::max(stop, text_at + drop);
            out += t.substr(text_at + drop, stop - text_at - drop);
            if (from >= text_at && from <= end) caret = std::max(text_at, std::min(from, stop) - std::min(drop, std::min(from, stop) - text_at)) + grown_before;
        } else {
            out += t.substr(at, least);
            out += mark;
            out += ' ';
            out += t.substr(at + least, end - at - least);
            if (!close.empty()) out += ' ', out += close;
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

// The lines the selection touches a second time, above or below; the caret goes to the new ones.
[[nodiscard]] inline Changed copyLines(std::string_view t, size_t from, size_t to, bool down) {
    if (from > to) std::swap(from, to);
    const size_t first = lineStart(t, from);
    const size_t last = lineEnd(t, to > from && to == lineStart(t, to) ? to - 1 : to);
    std::string out(t.substr(0, last));
    out += '\n', out += t.substr(first);
    const size_t by = down ? last - first + 1 : 0;
    return {std::move(out), from + by, to + by};
}

// The lines the selection touches, gone; the caret is where the next one starts.
[[nodiscard]] inline Changed deleteLines(std::string_view t, size_t from, size_t to) {
    if (from > to) std::swap(from, to);
    size_t first = lineStart(t, from);
    const size_t last = lineEnd(t, to > from && to == lineStart(t, to) ? to - 1 : to);
    std::string out(t.substr(0, first));
    if (last < t.size()) out += t.substr(last + 1);
    else if (first > 0) out.pop_back(), first = lineStart(out, out.size());        // the last line: its newline too
    return {std::move(out), first, first};
}

}  // namespace code
