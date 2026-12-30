// A folder opened as a project: what's in it, and text found in its files. Everything goes
// through the folder's descriptor (openat), as an app in the sandbox must.
#pragma once

#include "korean_text.h"
#include "shared/letter_case.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <dirent.h>
#include <fcntl.h>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace code {

struct Item {
    std::string name;
    bool folder = false;
};

// Folders nobody edits by hand: not walked for "open by name" or "find in files" (the tree
// still shows them, to be opened by a click).
[[nodiscard]] inline bool passedOver(std::string_view name) {
    for (const std::string_view n : {".git", "build", "builddir", "out", "node_modules", "subprojects", "target", ".cache", "__pycache__", ".venv", "dist"})
        if (name == n) return true;
    return false;
}

[[nodiscard]] inline bool nameBefore(const std::string& a, const std::string& b) {
    const auto low = [](char c) { return std::tolower(static_cast<unsigned char>(c)); };
    return std::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end(), [&](char x, char y) { return low(x) < low(y); });
}

// What's in the folder `under` ("" for the project's top): folders first, then files, by name.
[[nodiscard]] inline std::vector<Item> itemsIn(int top, const std::string& under) {
    std::vector<Item> out;
    const int fd = ::openat(top, under.empty() ? "." : under.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return out;
    DIR* d = ::fdopendir(fd);
    if (!d) { ::close(fd); return out; }
    while (const dirent* e = ::readdir(d)) {
        const std::string_view name = e->d_name;
        if (name == "." || name == ".." || name == ".git") continue;
        uint8_t type = e->d_type;
        struct stat st{};
        if (type == DT_UNKNOWN && ::fstatat(fd, e->d_name, &st, AT_SYMLINK_NOFOLLOW) == 0) type = S_ISDIR(st.st_mode) ? DT_DIR : S_ISREG(st.st_mode) ? DT_REG : DT_LNK;
        if (type == DT_DIR || type == DT_REG) out.push_back({std::string(name), type == DT_DIR});
    }
    ::closedir(d);
    std::sort(out.begin(), out.end(), [](const Item& a, const Item& b) { return a.folder != b.folder ? a.folder : nameBefore(a.name, b.name); });
    return out;
}

// Every file of the project, as paths from its top ("src/main.cc"), at most `most`; the
// folders in passedOver() aren't gone into. `stop`: set from another thread to end it early.
inline void filesIn(int top, const std::string& under, std::vector<std::string>& out, size_t most = 20000, const std::atomic<bool>* stop = nullptr, int depth = 0) {
    if (depth > 16 || out.size() >= most || (stop && stop->load())) return;
    std::vector<std::string> folders;
    for (const Item& item : itemsIn(top, under)) {
        const std::string path = under.empty() ? item.name : under + "/" + item.name;
        if (item.folder) {
            if (!passedOver(item.name)) folders.push_back(path);
        } else if (out.size() < most) {
            out.push_back(path);
        }
    }
    for (const auto& f : folders) filesIn(top, f, out, most, stop, depth + 1);
}

// A whole file's text; false for one that can't be read, is over `most` bytes, or isn't
// text (a NUL in its first part).
[[nodiscard]] inline bool readText(int top, const std::string& path, std::string& text, size_t most = 2u << 20) {
    const int fd = ::openat(top, path.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return false;
    struct stat st{};
    if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || static_cast<size_t>(st.st_size) > most) { ::close(fd); return false; }
    text.resize(static_cast<size_t>(st.st_size));
    size_t got = 0;
    while (got < text.size()) {
        const ssize_t n = ::read(fd, text.data() + got, text.size() - got);
        if (n <= 0) break;
        got += static_cast<size_t>(n);
    }
    ::close(fd);
    text.resize(got);
    return text.find('\0', 0) == std::string::npos || text.find('\0', 0) >= 4096;
}

// The same, one in the older Korean encoding as what it says; `korean`: it was.
[[nodiscard]] inline bool readShown(int top, const std::string& path, std::string& text, bool* korean = nullptr) {
    if (!readText(top, path, text)) return false;
    auto said = koreantext::read(text);
    if (korean) *korean = said.has_value();
    if (said) text = std::move(*said);
    return true;
}

struct Hit {
    std::string path;
    int line = 0, column = 0;      // from 1
    std::string text;              // the line, without its end, cut to a readable length
};

struct Wanted {
    std::string text;
    bool match_case = false, whole_word = false;
};

// Where `wanted` is in one file's text, a hit for each place.
inline void findIn(std::string_view text, const Wanted& wanted, const std::string& path, std::vector<Hit>& out, size_t most = 2000) {
    if (wanted.text.empty()) return;
    const std::string low = wanted.match_case ? std::string() : fbx::shared::lowerCase(text);   // (as long as it was)
    const std::string_view in = wanted.match_case ? text : low;
    const std::string what = wanted.match_case ? wanted.text : fbx::shared::lowerCase(wanted.text);
    const auto word = [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || static_cast<unsigned char>(c) >= 0x80; };
    int line = 1;
    size_t line_start = 0;
    for (size_t i = 0; i + wanted.text.size() <= text.size() && out.size() < most; ++i) {
        if (text[i] == '\n') { ++line, line_start = i + 1; continue; }
        if (in[i] != what[0] || in.compare(i, what.size(), what) != 0) continue;
        const size_t k = what.size();
        if (wanted.whole_word && ((i > 0 && word(text[i - 1])) || (i + k < text.size() && word(text[i + k])))) continue;
        size_t end = text.find('\n', i);
        if (end == std::string_view::npos) end = text.size();
        size_t cut = line_start + std::min<size_t>(end - line_start, 240);
        while (cut < end && cut > line_start && (static_cast<unsigned char>(text[cut]) & 0xC0) == 0x80) --cut;   // (between letters)
        std::string shown(text.substr(line_start, cut - line_start));
        if (!shown.empty() && shown.back() == '\r') shown.pop_back();
        out.push_back({path, line, static_cast<int>(i - line_start) + 1, std::move(shown)});
        i += k - 1;
    }
}

// …and in every file of the project.
[[nodiscard]] inline std::vector<Hit> findInProject(int top, const Wanted& wanted, size_t most = 2000, const std::atomic<bool>* stop = nullptr) {
    std::vector<Hit> out;
    std::vector<std::string> files;
    filesIn(top, "", files, 20000, stop);
    std::string text;
    for (const auto& path : files) {
        if (out.size() >= most || (stop && stop->load())) break;
        if (readShown(top, path, text)) findIn(text, wanted, path, out, most);
    }
    return out;
}

}  // namespace code
