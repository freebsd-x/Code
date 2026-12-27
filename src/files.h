// What Code does to the project's files: saved whole, made, renamed, removed. Everything goes
// through the folder's descriptor, which the kernel holds the app to.
#pragma once

#include "project.h"

#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

namespace code {

[[nodiscard]] inline std::string folderOf(const std::string& path) {
    const size_t slash = path.rfind('/');
    return slash == std::string::npos ? std::string() : path.substr(0, slash);
}
[[nodiscard]] inline std::string nameOf(const std::string& path) {
    const size_t slash = path.rfind('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
}
[[nodiscard]] inline std::string joined(const std::string& folder, const std::string& name) { return folder.empty() ? name : folder + "/" + name; }

// Why a name can't be a file's, in words, or "".
[[nodiscard]] inline std::string wrongName(const std::string& name) {
    if (name.empty()) return "Type a name.";
    if (name == "." || name == ".." || name.find('/') != std::string::npos) return "A name can't have a / in it.";
    if (name.size() > 255) return "That name is too long.";
    return {};
}

// A file as it was when read or saved, to see that another program changed it since.
struct Stamp {
    long long size = -1, seconds = 0, part = 0;
    ino_t file = 0;
    bool operator==(const Stamp&) const = default;
};
[[nodiscard]] inline Stamp stampOf(int top, const std::string& path) {
    struct stat st{};
    if (::fstatat(top, path.c_str(), &st, AT_SYMLINK_NOFOLLOW) != 0) return {};
    return {static_cast<long long>(st.st_size), static_cast<long long>(st.st_mtim.tv_sec), static_cast<long long>(st.st_mtim.tv_nsec), st.st_ino};
}

// Written beside the old file, then put in its place, so that a full disk or a crash leaves
// one of the two whole. It keeps the old one's mode (a script stays one that runs). errno says why not.
[[nodiscard]] inline bool saveText(int top, const std::string& path, const std::string& text) {
    struct stat old{};
    const mode_t mode = ::fstatat(top, path.c_str(), &old, AT_SYMLINK_NOFOLLOW) == 0 ? old.st_mode & 0777 : 0644;
    const std::string beside = joined(folderOf(path), "." + nameOf(path) + ".code-new");
    (void)::unlinkat(top, beside.c_str(), 0);          // (left by a crash)
    const int fd = ::openat(top, beside.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) return false;
    size_t at = 0;
    bool ok = true;
    while (ok && at < text.size()) {
        const ssize_t n = ::write(fd, text.data() + at, text.size() - at);
        if (n > 0) at += static_cast<size_t>(n);
        else ok = n < 0 && errno == EINTR;
    }
    ok = ok && ::fchmod(fd, mode) == 0 && ::fsync(fd) == 0;
    int why = errno;
    if (::close(fd) != 0 && ok) ok = false, why = errno;
    if (ok && ::renameat(top, beside.c_str(), top, path.c_str()) == 0) return true;
    if (ok) why = errno;
    (void)::unlinkat(top, beside.c_str(), 0);
    errno = why;
    return false;
}

// A new, empty file or folder; never over one there is.
[[nodiscard]] inline bool makeNew(int top, const std::string& path, bool folder) {
    if (folder) return ::mkdirat(top, path.c_str(), 0755) == 0;
    const int fd = ::openat(top, path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0644);
    if (fd < 0) return false;
    ::close(fd);
    return true;
}

// Another name in the same folder; never over a file there is.
[[nodiscard]] inline bool rename(int top, const std::string& from, const std::string& to) {
    struct stat st{};
    if (::fstatat(top, to.c_str(), &st, AT_SYMLINK_NOFOLLOW) == 0) {
        struct stat was{};
        // (The same file: only the case of its letters changes.)
        if (::fstatat(top, from.c_str(), &was, AT_SYMLINK_NOFOLLOW) != 0 || was.st_ino != st.st_ino || was.st_dev != st.st_dev) { errno = EEXIST; return false; }
    }
    return ::renameat(top, from.c_str(), top, to.c_str()) == 0;
}

// A file, or a folder with all that's in it. Links are removed, never followed.
[[nodiscard]] inline bool removeAll(int top, const std::string& path, int depth = 0) {
    struct stat st{};
    if (path.empty() || depth > 64) { errno = EINVAL; return false; }
    if (::fstatat(top, path.c_str(), &st, AT_SYMLINK_NOFOLLOW) != 0) return false;
    if (!S_ISDIR(st.st_mode)) return ::unlinkat(top, path.c_str(), 0) == 0;
    const int fd = ::openat(top, path.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    DIR* d = fd < 0 ? nullptr : ::fdopendir(fd);
    if (!d) return false;
    std::vector<std::string> names;
    while (const dirent* e = ::readdir(d))
        if (const std::string n = e->d_name; n != "." && n != "..") names.push_back(n);
    ::closedir(d);
    for (const auto& n : names)
        if (!removeAll(top, joined(path, n), depth + 1)) return false;
    return ::unlinkat(top, path.c_str(), AT_REMOVEDIR) == 0;
}

}  // namespace code
