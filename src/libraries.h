// A project's libraries, from Meson's public list (the WrapDB): what `meson wrap list` says, a
// library's .wrap, its licence, and the line in meson.build that uses it. No window, nothing run here.
#pragma once

#include "project.h"

#include <algorithm>
#include <cctype>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace code::lib {

[[nodiscard]] inline std::string_view trimmed(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    return s;
}

// A name that can go in a command and between quotes in meson.build: the list comes from outside.
[[nodiscard]] inline bool goodName(std::string_view s) {
    return !s.empty() && s.size() <= 64 && std::isalnum(static_cast<unsigned char>(s.front())) &&
           std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '+'; });
}

template <class Each>
void eachLine(std::string_view text, Each each) {
    while (!text.empty()) {
        const size_t end = text.find('\n');
        each(text.substr(0, end));
        if (end == std::string_view::npos) break;
        text.remove_prefix(end + 1);
    }
}

// `meson wrap list`: a name on each line; what else is said there isn't one.
[[nodiscard]] inline std::vector<std::string> namesIn(std::string_view output) {
    std::vector<std::string> names;
    eachLine(output, [&](std::string_view line) {
        if (const auto name = trimmed(line); goodName(name)) names.emplace_back(name);
    });
    return names;
}

// What to look for in the list when a build misses this header or dependency. A library's header
// is mostly in a folder of its name, or has its name; the ones that aren't are told here.
[[nodiscard]] inline std::string likelyName(std::string_view missing) {
    std::string low;
    for (const char c : missing) low += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    static constexpr std::pair<std::string_view, std::string_view> kOthers[] = {
        {"sdl.h", "sdl2"}, {"sdl_image.h", "sdl2_image"}, {"sdl_mixer.h", "sdl2_mixer"}, {"sdl_ttf.h", "sdl2_ttf"},
        {"gl/glew.h", "glew"}, {"al/", "openal-soft"}, {"png.h", "libpng"}, {"jpeglib.h", "libjpeg-turbo"}, {"turbojpeg.h", "libjpeg-turbo"},
        {"ft2build.h", "freetype2"}, {"freetype/", "freetype2"}, {"nlohmann/", "nlohmann_json"}, {"webp/", "libwebp"}, {"hb.h", "harfbuzz"},
        {"google/protobuf/", "protobuf"}, {"gmock/", "gtest"}, {"uv.h", "libuv"}, {"bzlib.h", "bzip2"}, {"toml++/", "tomlplusplus"},
        {"libxml/", "libxml2"}, {"lauxlib.h", "lua"}, {"lualib.h", "lua"},
    };
    for (const auto& [begin, name] : kOthers)
        if (begin.back() == '/' ? low.starts_with(begin) : low == begin) return std::string(name);
    low = low.substr(0, low.find('/'));
    for (const std::string_view end : {".hpp", ".hxx", ".hh", ".h"})
        if (low.size() > end.size() && low.ends_with(end)) { low.resize(low.size() - end.size()); break; }
    return goodName(low) ? low : std::string();
}

// ── subprojects/<name>.wrap ──
struct Wrap {
    std::string version;                    // "2.4.1-4": the library's, and the list's own count
    std::string folder;                     // under subprojects/
    std::vector<std::string> provides;      // the names for dependency('…'), the first the main one
};
[[nodiscard]] inline std::optional<Wrap> readWrap(std::string_view name, std::string_view text) {
    if (!goodName(name)) return std::nullopt;
    Wrap w;
    std::string section;
    bool good = true;
    eachLine(text, [&](std::string_view raw) {
        const auto line = trimmed(raw);
        if (line.empty() || line.front() == '#' || line.front() == ';') return;
        if (line.front() == '[') { section = std::string(line.substr(1, line.find(']') - 1)); return; }
        const size_t eq = line.find('=');
        if (eq == std::string_view::npos) return;
        const auto key = trimmed(line.substr(0, eq)), value = trimmed(line.substr(eq + 1));
        if (section == "provide") {
            if (key == "program_names") return;
            if (key != "dependency_names") { if (goodName(key)) w.provides.emplace_back(key); return; }
            for (auto rest = value; !rest.empty();) {
                const size_t comma = rest.find(',');
                if (const auto one = trimmed(rest.substr(0, comma)); goodName(one)) w.provides.emplace_back(one);
                if (comma == std::string_view::npos) break;
                rest.remove_prefix(comma + 1);
            }
        } else if (section.starts_with("wrap-")) {
            if (key == "wrapdb_version") w.version = std::string(value);
            if (key == "directory") { w.folder = std::string(value); good = good && goodName(value); }     // (never out of subprojects/)
        }
    });
    if (!good || !section.size()) return std::nullopt;
    if (w.folder.empty()) w.folder = std::string(name);
    // The one that's named as the library is comes first: gtest gives gtest_main too.
    if (const auto it = std::find(w.provides.begin(), w.provides.end(), name); it != w.provides.end()) std::rotate(w.provides.begin(), it, it + 1);
    if (w.provides.empty()) w.provides.emplace_back(name);
    return w;
}

// ── Licences ──
struct Licence {
    std::string name;           // "" : not known, to be read by the person
    bool shares = false;        // the GPL and its like: it asks something of the app it goes into
};
// Which of a library's top files have its licence. (LICENSE.build is the list's own, for the build files it adds.)
[[nodiscard]] inline bool isLicenceFile(std::string_view file) {
    std::string up;
    for (const char c : file) up += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return up != "LICENSE.BUILD" && (up.starts_with("LICENSE") || up.starts_with("LICENCE") || up.starts_with("COPYING") || up == "UNLICENSE");
}
// By its words, not by what a meson.build says of it: Box2D's says zlib, and its licence is the MIT one.
[[nodiscard]] inline Licence licenceOf(std::string_view text) {
    std::string t;
    for (const char c : text.substr(0, 200000)) {
        if (std::isspace(static_cast<unsigned char>(c))) { if (!t.empty() && t.back() != ' ') t += ' '; }
        else t += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    const auto has = [&](std::string_view s) { return t.find(s) != std::string::npos; };
    const auto version = [&](std::string_view title) -> std::string {
        const size_t at = t.find(title);
        const size_t v = at == std::string::npos ? at : t.find("version ", at);
        if (v == std::string::npos || v > at + title.size() + 40) return {};
        std::string n;
        for (size_t i = v + 8; i < t.size() && (std::isdigit(static_cast<unsigned char>(t[i])) || t[i] == '.'); ++i) n += t[i];
        while (!n.empty() && n.back() == '.') n.pop_back();
        return n.empty() ? n : " " + n;
    };
    // The ones that ask for more first: a file may hold several, and those count.
    if (has("gnu affero general public license")) return {"AGPL" + version("gnu affero general public license"), true};
    const bool lesser = has("gnu lesser general public license") || has("gnu library general public license");
    // (The GPL's own text names the Lesser one at its end, and the Lesser one the GPL.)
    const size_t gpl = t.find("gnu general public license"), lgpl = std::min(t.find("gnu lesser general public license"), t.find("gnu library general public license"));
    if (gpl != std::string::npos && (!lesser || gpl < lgpl)) return {"GPL" + version("gnu general public license"), true};
    if (lesser) return {"LGPL" + version(has("gnu lesser general public license") ? "gnu lesser general public license" : "gnu library general public license"), true};
    if (has("mozilla public license")) return {"MPL" + version("mozilla public license"), true};
    if (has("apache license") && has("version 2.0")) return {"Apache 2.0", false};
    if (has("boost software license")) return {"Boost", false};
    if (has("permission is hereby granted, free of charge, to any person obtaining a copy")) return {"MIT", false};
    if (has("redistribution and use in source and binary forms")) return {has("neither the name") ? "BSD, 3 clauses" : "BSD, 2 clauses", false};
    if (has("permission to use, copy, modify, and/or distribute this software for any purpose") ||
        has("permission to use, copy, modify, and distribute this software for any purpose")) return {"ISC", false};
    if (has("altered source versions must be plainly marked as such")) return {"zlib", false};
    if (has("this is free and unencumbered software released into the public domain")) return {"public domain", false};
    return {};
}

// ── meson.build ──
// Where what begins at `i` ends, one past it: a string, a comment, or one character.
[[nodiscard]] inline size_t past(std::string_view s, size_t i) {
    if (s[i] == '#') { const size_t e = s.find('\n', i); return e == std::string_view::npos ? s.size() : e; }
    if (s[i] != '\'') return i + 1;
    if (s.substr(i).starts_with("'''")) { const size_t e = s.find("'''", i + 3); return e == std::string_view::npos ? s.size() : e + 3; }
    for (size_t k = i + 1; k < s.size(); ++k) {
        if (s[k] == '\\') { ++k; continue; }
        if (s[k] == '\'' || s[k] == '\n') return k + 1;
    }
    return s.size();
}
// The bracket that closes the one at `open`.
[[nodiscard]] inline std::optional<size_t> closing(std::string_view s, size_t open) {
    int deep = 0;
    for (size_t i = open; i < s.size(); i = past(s, i)) {
        if (s[i] == '(' || s[i] == '[' || s[i] == '{') ++deep;
        if ((s[i] == ')' || s[i] == ']' || s[i] == '}') && --deep == 0) return i;
    }
    return std::nullopt;
}

using Span = std::pair<size_t, size_t>;     // from, one past

// What's between two brackets, taken apart at its commas; comments and spaces at the ends left out.
[[nodiscard]] inline std::vector<Span> pieces(std::string_view s, size_t from, size_t to) {
    std::vector<Span> out;
    size_t begin = std::string_view::npos, end = from;
    const auto done = [&] { if (begin != std::string_view::npos) out.emplace_back(begin, end); begin = std::string_view::npos; };
    for (size_t i = from; i < to;) {
        size_t next = past(s, i);
        if (s[i] == ',') { done(); i = next; continue; }
        if (s[i] == '(' || s[i] == '[' || s[i] == '{') next = closing(s, i).value_or(to - 1) + 1;
        if (s[i] != '#' && !std::isspace(static_cast<unsigned char>(s[i]))) {
            if (begin == std::string_view::npos) begin = i;
            end = next;
        }
        i = next;
    }
    done();
    return out;
}

// The brackets of executable('program', …).
[[nodiscard]] inline std::optional<Span> programsCall(std::string_view s, std::string_view program) {
    for (size_t i = 0; i < s.size(); i = past(s, i)) {
        if (!s.substr(i).starts_with("executable")) continue;
        if (i > 0 && (std::isalnum(static_cast<unsigned char>(s[i - 1])) || s[i - 1] == '_')) continue;
        size_t open = i + 10;
        while (open < s.size() && (s[open] == ' ' || s[open] == '\t')) ++open;
        if (open >= s.size() || s[open] != '(') continue;
        const auto close = closing(s, open);
        if (!close) return std::nullopt;
        const auto args = pieces(s, open + 1, *close);
        if (!args.empty() && s.substr(args[0].first, args[0].second - args[0].first) == "'" + std::string(program) + "'") return Span{open, *close};
    }
    return std::nullopt;
}

// `dependencies : …` in it: what's after the colon.
[[nodiscard]] inline std::optional<Span> dependenciesIn(std::string_view s, Span call) {
    for (const auto& [from, to] : pieces(s, call.first + 1, call.second)) {
        if (!s.substr(from, to - from).starts_with("dependencies")) continue;
        size_t i = from + 12;
        while (i < to && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
        if (i >= to || s[i] != ':') continue;
        ++i;
        while (i < to && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
        return Span{i, to};
    }
    return std::nullopt;
}

// Whether this piece is dependency('name', …).
[[nodiscard]] inline bool asksFor(std::string_view piece, std::string_view name) {
    if (!piece.starts_with("dependency")) return false;
    const size_t open = piece.find('(');
    if (open == std::string_view::npos || !trimmed(piece.substr(10, open - 10)).empty()) return false;
    return trimmed(piece.substr(open + 1)).starts_with("'" + std::string(name) + "'");
}

// The one as it's written: in the app itself (static), and its headers' warnings not among the app's.
[[nodiscard]] inline std::string asWritten(std::string_view name) {
    return "dependency('" + std::string(name) + "', default_options : ['default_library=static'], include_type : 'system')";
}

[[nodiscard]] inline bool uses(std::string_view meson, std::string_view program, std::string_view name) {
    const auto call = programsCall(meson, program);
    const auto deps = call ? dependenciesIn(meson, *call) : std::nullopt;
    if (!deps) return false;
    const bool list = meson[deps->first] == '[';
    for (const auto& [from, to] : list ? pieces(meson, deps->first + 1, closing(meson, deps->first).value_or(deps->second)) : std::vector<Span>{*deps})
        if (asksFor(meson.substr(from, to - from), name)) return true;
    return false;
}

// meson.build with the library added to that program. nullopt: it can't be done surely (no such
// program written plainly there, or its dependencies come from a sum or a variable's list): then the
// person is given the line to put in. As it was, if it's there already.
[[nodiscard]] inline std::optional<std::string> with(std::string_view meson, std::string_view program, std::string_view name) {
    if (!goodName(name)) return std::nullopt;
    const auto call = programsCall(meson, program);
    if (!call) return std::nullopt;
    std::string s(meson);
    if (uses(meson, program, name)) return s;
    const auto deps = dependenciesIn(meson, *call);
    if (!deps) {
        const auto args = pieces(meson, call->first + 1, call->second);
        // In a line of its own, as far in as the last argument that begins one.
        size_t in = 2;
        for (const auto& [from, to] : args) {
            const size_t nl = meson.rfind('\n', from);
            const size_t line = nl == std::string_view::npos ? 0 : nl + 1;
            if (line > call->first && trimmed(meson.substr(line, from - line)).empty()) in = from - line;
        }
        s.insert(args.back().second, ",\n" + std::string(in, ' ') + "dependencies : " + asWritten(name));
        return s;
    }
    const auto [from, to] = *deps;
    if (meson[from] == '[') {
        const auto close = closing(meson, from);
        if (!close || *close + 1 != to) return std::nullopt;       // ([a] + more)
        const auto there = pieces(meson, from + 1, *close);
        if (there.empty()) s.insert(from + 1, asWritten(name));
        else s.insert(there.back().second, ", " + asWritten(name));
        return s;
    }
    // One alone: a call, or a name. (A name may be a list: lists in a list are fine to meson.)
    const auto one = meson.substr(from, to - from);
    const size_t open = one.find_first_of("([");
    const bool call_alone = open != std::string_view::npos && one[open] == '(' && closing(meson, from + open) == to - 1 &&
                            std::all_of(one.begin(), one.begin() + static_cast<std::ptrdiff_t>(open), [](unsigned char c) { return std::isalnum(c) || c == '_' || c == '.' || c == ' '; });
    const bool name_alone = std::all_of(one.begin(), one.end(), [](unsigned char c) { return std::isalnum(c) || c == '_'; });
    if (!call_alone && !name_alone) return std::nullopt;
    s.insert(to, ", " + asWritten(name) + "]");
    s.insert(from, "[");
    return s;
}

// And taken out again. nullopt: it isn't written there as something that can be taken out surely.
[[nodiscard]] inline std::optional<std::string> without(std::string_view meson, std::string_view program, std::string_view name) {
    const auto call = programsCall(meson, program);
    const auto deps = call ? dependenciesIn(meson, *call) : std::nullopt;
    if (!deps) return std::nullopt;
    std::string s(meson);
    if (meson[deps->first] != '[') {
        if (!asksFor(meson.substr(deps->first, deps->second - deps->first), name)) return std::nullopt;
        s.replace(deps->first, deps->second - deps->first, "[]");
        return s;
    }
    const auto close = closing(meson, deps->first);
    if (!close) return std::nullopt;
    const auto there = pieces(meson, deps->first + 1, *close);
    for (size_t i = 0; i < there.size(); ++i) {
        const auto [from, to] = there[i];
        if (!asksFor(meson.substr(from, to - from), name)) continue;
        // With the comma before it, or, the first one, the comma and the space after it.
        const size_t begin = i > 0 ? there[i - 1].second : from, end = i > 0 || there.size() < 2 ? to : there[1].first;
        for (size_t k = begin; k < end; k = past(meson, k))
            if (meson[k] == '#') return std::nullopt;       // (somebody's note would go with it)
        s.erase(begin, end - begin);
        return s;
    }
    return std::nullopt;
}

// ── The project's own ──
struct Had {
    std::string name;
    Wrap wrap;
    bool here = false;                      // its source is in subprojects/
    Licence licence;
    std::string licence_file;               // from the project's top; "": it has none at its top
    bool used = false;                      // the program asks for it
};
[[nodiscard]] inline std::optional<Had> readHad(int top, const std::string& name, std::string_view meson, std::string_view program) {
    std::string text;
    if (!goodName(name) || !readText(top, "subprojects/" + name + ".wrap", text)) return std::nullopt;
    const auto wrap = readWrap(name, text);
    if (!wrap) return std::nullopt;
    Had had;
    had.name = name, had.wrap = *wrap;
    const std::string in = "subprojects/" + wrap->folder;
    for (const Item& item : itemsIn(top, in)) {
        had.here = true;
        if (item.folder || !isLicenceFile(item.name) || !readText(top, in + "/" + item.name, text)) continue;
        const Licence l = licenceOf(text);
        // (Of several, the one that asks for more; else the first that's known.)
        if (had.licence_file.empty() || (l.shares && !had.licence.shares) || (had.licence.name.empty() && !l.name.empty()))
            had.licence = l, had.licence_file = in + "/" + item.name;
    }
    for (const std::string& p : wrap->provides) had.used = had.used || uses(meson, program, p);
    return had;
}
[[nodiscard]] inline std::vector<Had> allHad(int top, std::string_view meson, std::string_view program) {
    std::vector<Had> all;
    for (const Item& item : itemsIn(top, "subprojects"))
        if (!item.folder && item.name.ends_with(".wrap"))
            if (auto had = readHad(top, item.name.substr(0, item.name.size() - 5), meson, program)) all.push_back(std::move(*had));
    return all;
}

// The lines of `now` that aren't as they were, to be shown before they're written.
[[nodiscard]] inline std::string changedLines(std::string_view was, std::string_view now) {
    const size_t least = std::min(was.size(), now.size());
    size_t head = 0, tail = 0;
    while (head < least && was[head] == now[head]) ++head;
    while (tail < least - head && was[was.size() - 1 - tail] == now[now.size() - 1 - tail]) ++tail;
    if (head + tail >= now.size()) return {};
    const size_t before = head == 0 ? std::string_view::npos : now.rfind('\n', head - 1);
    const size_t from = before == std::string_view::npos ? 0 : before + 1, to = now.find('\n', now.size() - tail);
    return std::string(now.substr(from, to == std::string_view::npos ? to : to - from));
}

// `meson wrap status`: " fmt not up to date. Have 9.1.0 2, but 12.0.0 1 is available." The names
// that have a newer one, and which: {"fmt", "12.0.0-1"}.
[[nodiscard]] inline std::vector<std::pair<std::string, std::string>> newerIn(std::string_view output) {
    std::vector<std::pair<std::string, std::string>> out;
    eachLine(output, [&](std::string_view raw) {
        const auto line = trimmed(raw);
        constexpr std::string_view kOld = " not up to date. Have ", kBut = ", but ", kEnd = " is available.";
        const size_t old = line.find(kOld), but = line.find(kBut);
        if (old == std::string_view::npos || but == std::string_view::npos || but < old || !line.ends_with(kEnd)) return;
        const size_t from = but + kBut.size(), to = line.size() - kEnd.size();
        if (to <= from || !goodName(line.substr(0, old))) return;
        std::string version(line.substr(from, to - from));
        if (const size_t space = version.rfind(' '); space != std::string::npos) version[space] = '-';
        if (goodName(version)) out.emplace_back(line.substr(0, old), std::move(version));
    });
    return out;
}

// What's run in the project's folder, by meson: nothing of the library's own runs in these.
[[nodiscard]] inline std::string statusCommand() { return "meson wrap status"; }
[[nodiscard]] inline std::string updateCommand(const std::string& name) {
    return goodName(name) ? "meson wrap update " + name + " && meson subprojects download " + name : std::string();
}
[[nodiscard]] inline std::string listCommand() { return "meson wrap list"; }
[[nodiscard]] inline std::string getCommand(const std::string& name) {
    return goodName(name) ? "mkdir -p subprojects && meson wrap install " + name + " && meson subprojects download " + name : std::string();
}

}  // namespace code::lib
