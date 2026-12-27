// What Git says of the project: which files changed since the last commit, and the lines that
// did in the file shown. Git itself is run by the desktop (runner.h), only in a folder whose
// authors are trusted: a repository's own settings can name programs that Git starts. Here are
// the commands, what's read out of their answers, and the comparing of lines.
#pragma once

#include "commands.h"
#include "files.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace code::git {

struct Change {
    std::string path;                                 // from the project's top
    char kind = 'M';                                  // M changed, A new, D deleted, U not settled between two sides
    bool to_add = false;                              // the folder's file isn't what Git has noted
    bool operator==(const Change&) const = default;
};
struct Status {
    std::string branch;
    std::string head;                                 // the last commit, "" before the first
    std::vector<Change> changes;
};

[[nodiscard]] inline std::string asWord(std::string_view s) {
    std::string out = "'";
    for (const char c : s) out += c == '\'' ? std::string("'\\''") : std::string(1, c);
    return out + "'";
}

// Where the project is in the repository, the last commit ("HEAD" before the first), the
// branch, and a line for each file. Without Git's warnings, which would come in between.
[[nodiscard]] inline std::string statusCommand() {
    return "exec 2>/dev/null\ngit rev-parse --show-prefix HEAD\ngit --no-optional-locks status --porcelain -b -uall --no-renames .";
}
// The file as the last commit has it, in letters that a terminal leaves alone.
[[nodiscard]] inline std::string shownCommand(const std::string& path) { return "set -o pipefail;git show " + asWord("HEAD:./" + path) + " 2>/dev/null|base64"; }

// The files a commit is made from, for its message and its two lists: they're too long for a
// command. Written in the project's top folder, and removed after.
inline constexpr const char* kMessage = ".code-m";
inline constexpr const char* kToAdd = ".code-a";
inline constexpr const char* kFiles = ".code-f";
[[nodiscard]] inline std::string commitCommand(bool adds) {
    return "export GIT_LITERAL_PATHSPECS=1 P=--pathspec-from-file=.code-\n" + std::string(adds ? "git add -A ${P}a&&" : "") + "git commit -qF .code-m ${P}f";
}

// A path as Git prints it: in quotes, with \ and octal numbers, when it has letters out of the ordinary.
[[nodiscard]] inline std::string unquoted(std::string_view s) {
    if (s.size() < 2 || s.front() != '"' || s.back() != '"') return std::string(s);
    s = s.substr(1, s.size() - 2);
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '\\' || i + 1 == s.size()) { out += s[i]; continue; }
        const char c = s[++i];
        if (c >= '0' && c <= '3' && i + 2 < s.size()) {
            out += static_cast<char>((c - '0') * 64 + (s[i + 1] - '0') * 8 + (s[i + 2] - '0'));
            i += 2;
            continue;
        }
        constexpr std::string_view letters = "abtnvfr", are = "\a\b\t\n\v\f\r";
        const size_t at = letters.find(c);
        out += at == std::string_view::npos ? c : are[at];
    }
    return out;
}
// One path of a list that Git reads from a file.
[[nodiscard]] inline std::string listed(const std::string& path) {
    const bool plain = !path.starts_with('"') && std::none_of(path.begin(), path.end(), [](char c) { return static_cast<unsigned char>(c) < 32; });
    if (plain) return path + "\n";
    std::string out = "\"";
    for (const char c : path) {
        const auto u = static_cast<unsigned char>(c);
        if (c == '"' || c == '\\') out += '\\', out += c;
        else if (u < 32) out += '\\', out += static_cast<char>('0' + u / 64), out += static_cast<char>('0' + u / 8 % 8), out += static_cast<char>('0' + u % 8);
        else out += c;
    }
    return out + "\"\n";
}

// The answer to statusCommand(), or nothing: not a repository, or no Git.
[[nodiscard]] inline std::optional<Status> statusIn(std::string_view printed) {
    if (endedWith(printed) != 0) return std::nullopt;
    std::vector<std::string_view> lines;
    for (size_t at = 0; at < printed.size();) {
        const size_t end = std::min(printed.find('\n', at), printed.size());
        std::string_view line = printed.substr(at, end - at);
        if (line.ends_with('\r')) line.remove_suffix(1);
        lines.push_back(line);
        at = end + 1;
    }
    if (lines.size() < 3 || !lines[2].starts_with("## ")) return std::nullopt;
    const std::string prefix(lines[0]);
    Status s;
    if (lines[1] != "HEAD") s.head = lines[1];
    std::string_view branch = lines[2].substr(3);
    if (constexpr std::string_view fresh = "No commits yet on "; branch.starts_with(fresh)) branch.remove_prefix(fresh.size());
    if (branch.starts_with("HEAD (")) branch = "";    // (a commit looked at, no branch)
    s.branch = branch.substr(0, std::min(branch.find("..."), branch.find(' ')));
    for (size_t i = 3; i < lines.size(); ++i) {
        const std::string_view l = lines[i];
        if (l.starts_with("[ended ")) break;
        if (l.size() < 4 || l[2] != ' ') continue;
        const char x = l[0], y = l[1];
        Change c;
        c.path = unquoted(l.substr(3));
        if (!c.path.starts_with(prefix)) continue;
        c.path.erase(0, prefix.size());
        if (c.path.empty() || c.path == kMessage || c.path == kToAdd || c.path == kFiles) continue;
        c.to_add = y != ' ';
        if (x == 'U' || y == 'U' || (x == 'A' && y == 'A') || (x == 'D' && y == 'D')) c.kind = 'U';
        else if (y == 'D' || (x == 'D' && y == ' ')) c.kind = 'D';
        else if (x == '?' || x == 'A') c.kind = 'A';
        s.changes.push_back(std::move(c));
    }
    return s;
}

// The answer to shownCommand(): the file's text, or nothing when the last commit hasn't it.
[[nodiscard]] inline std::optional<std::string> shownIn(std::string_view printed) {
    if (endedWith(printed) != 0) return std::nullopt;
    printed = printed.substr(0, printed.rfind("[ended "));
    std::string out;
    uint32_t bits = 0;
    int have = 0, filled = 0;
    for (const char c : printed) {
        if (c == '\n' || c == '\r') continue;
        if (c == '=') { ++filled; continue; }
        const int v = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52 : c == '+' ? 62 : c == '/' ? 63 : -1;
        if (v < 0 || filled) return std::nullopt;
        bits = bits << 6 | static_cast<uint32_t>(v);
        if ((have += 6) >= 8) out += static_cast<char>(bits >> (have -= 8) & 0xFF);
    }
    if (filled > 2) return std::nullopt;
    return out;
}

// ── The lines that changed ──

struct LineChange {
    enum class Kind : uint8_t { Added, Changed, Removed } kind = Kind::Added;
    uint32_t line = 0, lines = 0;                     // of the text as it is, from 0; Removed: before this line, none
    bool operator==(const LineChange&) const = default;
};

// What made `now` out of `was`, line by line, as few changes as can be (Myers' way). Two texts
// with little in common, over `most` changes, are one change from the first to the last.
[[nodiscard]] inline std::vector<LineChange> changedLines(std::string_view was, std::string_view now, int most = 1000) {
    std::unordered_map<std::string_view, uint32_t> known;
    const auto numbered = [&known](std::string_view t) {
        std::vector<uint32_t> out;
        for (size_t at = 0; at <= t.size();) {
            const size_t end = std::min(t.find('\n', at), t.size());
            out.push_back(known.emplace(t.substr(at, end - at), static_cast<uint32_t>(known.size())).first->second);
            at = end + 1;
        }
        return out;
    };
    const std::vector<uint32_t> a = numbered(was), b = numbered(now);
    size_t head = 0, tail = 0;
    const size_t least = std::min(a.size(), b.size());
    while (head < least && a[head] == b[head]) ++head;
    while (tail < least - head && a[a.size() - 1 - tail] == b[b.size() - 1 - tail]) ++tail;
    const int n = static_cast<int>(a.size() - head - tail), m = static_cast<int>(b.size() - head - tail);

    std::vector<LineChange> out;
    const auto hunk = [&](int gone, int from, int come) {
        if (gone == 0 && come == 0) return;
        out.push_back({gone == 0 ? LineChange::Kind::Added : come == 0 ? LineChange::Kind::Removed : LineChange::Kind::Changed,
                       static_cast<uint32_t>(head) + static_cast<uint32_t>(from), static_cast<uint32_t>(come)});
    };
    if (n == 0 || m == 0) { hunk(n, 0, m); return out; }

    // v[k]: how far down `was` a way with d changes gets on the diagonal k; kept for every d,
    // to walk back along the shortest.
    const auto x_of = [&](int i) { return a[head + static_cast<size_t>(i)]; };
    const auto y_of = [&](int i) { return b[head + static_cast<size_t>(i)]; };
    const int cap = std::min(most, n + m);
    std::vector<int> v(static_cast<size_t>(2 * cap + 3), 0);
    const auto at = [cap](int k) { return static_cast<size_t>(k + cap + 1); };
    std::vector<std::vector<int>> trail;
    int d = 0;
    for (bool there = false; d <= cap; ++d) {
        trail.emplace_back(v.begin() + static_cast<std::ptrdiff_t>(at(-d - 1)), v.begin() + static_cast<std::ptrdiff_t>(at(d + 1)) + 1);
        for (int k = -d; k <= d && !there; k += 2) {
            int x = k == -d || (k != d && v[at(k - 1)] < v[at(k + 1)]) ? v[at(k + 1)] : v[at(k - 1)] + 1;
            while (x < n && x - k < m && x >= 0 && x - k >= 0 && x_of(x) == y_of(x - k)) ++x;
            v[at(k)] = x;
            there = x >= n && x - k >= m;
        }
        if (there) break;
    }
    if (d > cap) { hunk(n, 0, m); return out; }

    std::vector<std::pair<int, int>> same;            // lines both have, last first
    for (int x = n, y = m; d >= 0; --d) {
        const std::vector<int>& was_v = trail[static_cast<size_t>(d)];
        const auto of = [&](int k) { return was_v[static_cast<size_t>(k + d + 1)]; };
        const int k = x - y;
        const int from = k == -d || (k != d && of(k - 1) < of(k + 1)) ? k + 1 : k - 1;
        const int px = d == 0 ? 0 : of(from), py = d == 0 ? 0 : px - from;
        while (x > px && y > py) same.emplace_back(--x, --y);
        x = px, y = py;
    }
    int x = 0, y = 0;
    for (auto it = same.rbegin(); it != same.rend(); ++it) {
        hunk(it->first - x, y, it->second - y);
        x = it->first + 1, y = it->second + 1;
    }
    hunk(n - x, y, m - y);
    return out;
}

}  // namespace code::git
