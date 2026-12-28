// What a build printed, read for the mistakes in it: "src/main.cc:12:5: error: ..." becomes
// a file, a line and a message that a click can open.
#pragma once

#include <charconv>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace code {

struct Problem {
    enum class Kind { Error, Warning, Note };
    std::string file;        // as printed, or made whole by placed()
    int line = 0, column = 0;
    Kind kind = Kind::Error;
    std::string message;
};

// A line without the colour codes a compiler writes for a terminal.
inline std::string plain(std::string_view line) {
    std::string out;
    for (size_t i = 0; i < line.size(); ++i) {
        if (line[i] == '\x1b' && i + 1 < line.size() && line[i + 1] == '[') {
            i += 2;
            while (i < line.size() && !(line[i] >= '@' && line[i] <= '~')) ++i;
            continue;
        }
        if (line[i] != '\r') out += line[i];
    }
    return out;
}

// The mistake a line of output names, if it names one: clang's and gcc's
// "file:line:column: error: message" (the column may be missing), and meson's
// "file:line:column: ERROR: message".
inline std::optional<Problem> problemIn(std::string_view raw) {
    const std::string line = plain(raw);
    const std::string_view s = line;
    for (size_t colon = s.find(':'); colon != std::string_view::npos; colon = s.find(':', colon + 1)) {
        if (colon == 0) continue;
        Problem p;
        size_t at = colon + 1;
        const auto number = [&](int& into, int least) {
            const auto r = std::from_chars(s.data() + at, s.data() + s.size(), into);
            if (r.ec != std::errc() || into < least) return false;
            at = static_cast<size_t>(r.ptr - s.data());
            return at < s.size() && s[at] == ':';
        };
        if (!number(p.line, 1)) continue;
        ++at;
        const size_t after_line = at;
        if (number(p.column, 0)) ++at;   // (meson writes column 0)
        else p.column = 0, at = after_line;
        while (at < s.size() && s[at] == ' ') ++at;
        const std::string_view rest = s.substr(at);
        const auto begins = [&](std::string_view word) { return rest.substr(0, word.size()) == word; };
        size_t skip = 0;
        if (begins("error:") || begins("ERROR:")) p.kind = Problem::Kind::Error, skip = 6;
        else if (begins("fatal error:")) p.kind = Problem::Kind::Error, skip = 12;
        else if (begins("warning:") || begins("WARNING:")) p.kind = Problem::Kind::Warning, skip = 8;
        else if (begins("note:")) p.kind = Problem::Kind::Note, skip = 5;
        else continue;
        p.file = std::string(s.substr(0, colon));
        if (p.file.find(' ') != std::string::npos && p.file.find('/') == std::string::npos) continue;   // a sentence, not a file
        p.message = std::string(rest.substr(skip));
        while (!p.message.empty() && p.message.front() == ' ') p.message.erase(0, 1);
        return p;
    }
    return std::nullopt;
}

// A file a build named, from the project's top: the build ran in `build_folder` (from the
// top: "build"), and prints paths from there ("../src/main.cc"). "" if it's outside the project.
inline std::string placed(std::string_view build_folder, std::string_view file) {
    std::vector<std::string_view> parts;
    const auto add = [&parts](std::string_view path) {
        while (!path.empty()) {
            const size_t slash = path.find('/');
            const std::string_view part = path.substr(0, slash);
            if (part == "..") {
                if (parts.empty()) return false;
                parts.pop_back();
            } else if (!part.empty() && part != ".") {
                parts.push_back(part);
            }
            if (slash == std::string_view::npos) break;
            path.remove_prefix(slash + 1);
        }
        return true;
    };
    if (!file.empty() && file.front() == '/') return "";
    if (!add(build_folder) || !add(file)) return "";
    std::string out;
    for (const auto part : parts) out += (out.empty() ? "" : "/") + std::string(part);
    return out;
}

struct Count { int errors = 0, warnings = 0; };

// Every mistake in a build's whole output, in order, with how many of each (notes belong to
// the one before them and aren't counted).
inline std::vector<Problem> problemsIn(std::string_view output, Count* count = nullptr) {
    std::vector<Problem> out;
    while (!output.empty()) {
        const size_t end = output.find('\n');
        if (auto p = problemIn(output.substr(0, end))) {
            if (count && p->kind == Problem::Kind::Error) ++count->errors;
            if (count && p->kind == Problem::Kind::Warning) ++count->warnings;
            out.push_back(std::move(*p));
        }
        if (end == std::string_view::npos) break;
        output.remove_prefix(end + 1);
    }
    return out;
}

// What a build stopped for want of, if that's what a problem says: a header, as in its #include
// ("box2d/box2d.h"), or the name in dependency('…'). Clang's words, gcc's and meson's.
struct Missing {
    std::string name;
    bool header = false;
};
[[nodiscard]] inline std::optional<Missing> missingIn(const Problem& p) {
    if (p.kind != Problem::Kind::Error) return std::nullopt;
    const std::string_view m = p.message;
    if (m.starts_with("'")) {
        const size_t end = m.find('\'', 1);
        if (end != std::string_view::npos && end > 1 && m.substr(end + 1).starts_with(" file not found")) return Missing{std::string(m.substr(1, end - 1)), true};
    }
    if (const size_t end = m.find(": No such file or directory"); end != std::string_view::npos && end > 0 && m.find(' ') > end) return Missing{std::string(m.substr(0, end)), true};
    for (const std::string_view begin : {"Dependency \"", "Dependency '"}) {
        if (!m.starts_with(begin)) continue;
        const size_t end = m.find(begin.back(), begin.size());
        if (end != std::string_view::npos && end > begin.size() && m.substr(end).find("not found") != std::string_view::npos) return Missing{std::string(m.substr(begin.size(), end - begin.size())), false};
    }
    return std::nullopt;
}

}  // namespace code
