// The SDK's example apps: listed on Code's first page, and copied to a folder of the
// person's own to be changed. They're read from the SDK's folder (share/freebsdx/sdk).
#pragma once

#include "files.h"
#include "project.h"

#include "tools/xpkg_new.h"     // (what `xpkg new` makes and what Code does are the same)

#include <sstream>
#include <string>
#include <vector>

namespace code {

struct Example {
    std::string folder;      // in the SDK's: "examples/counter"
    std::string name;        // "Counter"
    std::string what;        // what it shows, in a few words
};

// The SDK's list, examples/list.txt: folder|name|what, a line for each.
[[nodiscard]] inline std::vector<Example> examplesIn(int sdk) {
    std::vector<Example> out;
    std::string text, line;
    if (sdk < 0 || !readText(sdk, "examples/list.txt", text)) return out;
    for (std::istringstream lines(text); std::getline(lines, line);) {
        const size_t a = line.find('|'), b = a == std::string::npos ? a : line.find('|', a + 1);
        if (line.empty() || line[0] == '#' || b == std::string::npos) continue;
        Example e{line.substr(0, a), line.substr(a + 1, b - a - 1), line.substr(b + 1)};
        // (An SDK without the games' or the 3D library hasn't their starters.)
        if (wrongName(nameOf(e.folder)).empty() && e.folder[0] != '/' && e.folder.find("..") == std::string::npos && !itemsIn(sdk, e.folder).empty())
            out.push_back(std::move(e));
    }
    return out;
}

// All that's in one folder into another that's there and empty: files and folders, a script
// still one that runs. Not what a build made, and no links. errno says why not.
// `as`: a new app's, by its own name where the starter's was.
struct NewName { std::string starter, name; };
[[nodiscard]] inline bool copyAll(int from, const std::string& at, int to, const std::string& into, const NewName& as = {}, int depth = 0) {
    if (depth > 8) { errno = ELOOP; return false; }
    for (const Item& item : itemsIn(from, at)) {
        const std::string source = joined(at, item.name),
                          copy = joined(into, item.folder && !as.name.empty() && item.name == as.starter + ".xapp" ? as.name + ".xapp" : item.name);
        if (item.folder) {
            if (passedOver(item.name)) continue;
            if (!makeNew(to, copy, true) || !copyAll(from, source, to, copy, as, depth + 1)) return false;
            continue;
        }
        struct stat st{};
        if (::fstatat(from, source.c_str(), &st, AT_SYMLINK_NOFOLLOW) != 0) return false;
        if (!S_ISREG(st.st_mode)) continue;
        std::string text;
        if (!readText(from, source, text)) { errno = EIO; return false; }
        const size_t dot = item.name.rfind('.');
        const std::string kind = dot == std::string::npos ? "" : item.name.substr(dot);
        if (!as.name.empty() && (kind == ".cc" || kind == ".h" || kind == ".build" || kind == ".sh" || kind == ".md" || kind == ".json"))
            text = xpkg_new::renamed(text, item.name, as.starter, as.name);
        // (Made with the mode it has: a file saved after it keeps it.)
        const int fd = ::openat(to, copy.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
        if (fd < 0) return false;
        const bool ok = ::fchmod(fd, st.st_mode & 0111 ? 0755 : 0644) == 0;
        ::close(fd);
        if (!ok || !saveText(to, copy, text)) return false;
    }
    return true;
}

// A copy of an example in `top`: its folder there ("Counter", or "Counter-2" where there's
// one), or "" with errno. What was copied of one that failed is removed.
// With a `name`, a new app of that name: its folder is called so, and must not be there.
[[nodiscard]] inline std::string copyExample(int sdk, const Example& e, int top, const std::string& name = "") {
    NewName as{"", name};
    if (!name.empty()) {
        for (const Item& item : itemsIn(sdk, e.folder))
            if (item.folder && item.name.ends_with(".xapp")) as.starter = item.name.substr(0, item.name.size() - 5);
        if (as.starter.empty() || !xpkg_new::whyNot(name).empty()) { errno = EINVAL; return {}; }
    }
    std::string base = name;
    if (name.empty())
        for (const char c : e.name)
            if (c != ' ') base += c;
    if (!wrongName(base).empty() || itemsIn(sdk, e.folder).empty()) { errno = ENOENT; return {}; }
    std::string folder = base;
    for (int n = 2; !makeNew(top, folder, true); ++n) {
        if (errno != EEXIST || n > 99 || !name.empty()) return {};
        folder = base + "-" + std::to_string(n);
    }
    if (copyAll(sdk, e.folder, top, folder, as)) return folder;
    const int why = errno;
    (void)removeAll(top, folder);
    errno = why;
    return {};
}

}  // namespace code
