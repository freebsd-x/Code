// Opening a file by typing part of its name: "xdc" finds "daemons/xdata/xdata.cc".
#pragma once

#include <algorithm>
#include <cctype>
#include <string>
#include <string_view>
#include <vector>

namespace code {

// How well `typed` fits `path`: its letters in order, anywhere, whatever their case. Higher
// is better; under 0, it doesn't fit. A fit in the file's own name counts more than one in
// its folders, letters next to each other more than scattered, a word's first letter more
// than one inside it.
inline int fit(std::string_view typed, std::string_view path) {
    if (typed.empty()) return 0;
    const size_t name_at = path.rfind('/') == std::string_view::npos ? 0 : path.rfind('/') + 1;
    const auto lower = [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); };
    // The best placing of the letters, not the first found ("hr" is helper_road's two words'
    // first letters, not the h and r inside "chrome"). worth[j]: the best so far with the
    // letter just placed at j.
    const size_t n = std::min<size_t>(path.size(), 512);
    const auto alone = [&](size_t at) {
        int score = 10;
        if (at >= name_at) score += 6;                                               // in the name itself
        const char before = at == 0 ? '/' : path[at - 1];
        if (before == '/' || before == '_' || before == '-' || before == '.' || before == ' ') score += 10;   // a word's first
        else if (std::isupper(static_cast<unsigned char>(path[at])) && std::islower(static_cast<unsigned char>(before))) score += 8;
        return score;
    };
    constexpr int kNone = -1000000;
    std::vector<int> worth(n, kNone), next(n, kNone);
    for (size_t j = 0; j < n; ++j)
        if (lower(path[j]) == lower(typed[0])) worth[j] = alone(j);
    for (size_t i = 1; i < typed.size(); ++i) {
        int before_best = kNone;                         // the best of worth[0 .. j-2]
        for (size_t j = 0; j < n; ++j) {
            if (j >= 2) before_best = std::max(before_best, worth[j - 2]);
            next[j] = kNone;
            if (j == 0 || lower(path[j]) != lower(typed[i])) continue;
            const int from = std::max(before_best, worth[j - 1] == kNone ? kNone : worth[j - 1] + 12);   // next to the one before
            if (from != kNone) next[j] = from + alone(j);
        }
        worth.swap(next);
    }
    const int best = *std::max_element(worth.begin(), worth.end());
    if (n == 0 || best == kNone) return -1;
    return best * 4 - static_cast<int>(std::min<size_t>(path.size(), 200)) / 4;    // shorter paths first, among equals
}

struct Found {
    std::string path;
    int fit = 0;
};

// The `most` best of `paths` for what's typed, best first; with nothing typed, the first ones as they are.
inline std::vector<Found> bestFits(std::string_view typed, const std::vector<std::string>& paths, size_t most = 50) {
    std::vector<Found> out;
    for (const auto& p : paths) {
        const int f = fit(typed, p);
        if (f >= 0) out.push_back({p, f});
        if (typed.empty() && out.size() >= most) break;
    }
    std::stable_sort(out.begin(), out.end(), [](const Found& a, const Found& b) { return a.fit > b.fit; });
    if (out.size() > most) out.resize(most);
    return out;
}

}  // namespace code
