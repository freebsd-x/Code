// What builds and runs a project, guessed from the files in its top folder; the user can type others.
#pragma once

#include "project.h"

#include <cctype>
#include <fcntl.h>
#include <sys/stat.h>
#include <string>
#include <string_view>

namespace code {

struct Commands {
    std::string build, run;
    std::string install{};      // an app of FreeBSD-X's: its bundle.sh, as the SDK's starters have
    bool operator==(const Commands&) const = default;
};

// The first program a meson.build makes: executable('hello', …). "" if none is seen.
[[nodiscard]] inline std::string programIn(std::string_view meson) {
    for (size_t at = 0; (at = meson.find("executable(", at)) != std::string_view::npos; at += 11) {
        const size_t line = meson.rfind('\n', at) == std::string_view::npos ? 0 : meson.rfind('\n', at) + 1;
        if (meson.substr(line, at - line).find('#') != std::string_view::npos) continue;      // in a comment
        size_t i = at + 11;
        while (i < meson.size() && std::isspace(static_cast<unsigned char>(meson[i]))) ++i;
        if (i >= meson.size() || meson[i] != '\'') continue;
        const size_t end = meson.find('\'', i + 1);
        if (end == std::string_view::npos) break;
        std::string name(meson.substr(i + 1, end - i - 1));
        bool plain = !name.empty();
        for (const char c : name) plain = plain && (std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_' || c == '.' || c == '+');
        if (plain) return name;
    }
    return {};
}

// Whether the folder's script puts its app in the launcher: a bundle.sh that runs, beside the app's .xapp.
[[nodiscard]] inline bool installs(int top) {
    struct stat st{};
    if (::fstatat(top, "bundle.sh", &st, AT_SYMLINK_NOFOLLOW) != 0 || !S_ISREG(st.st_mode) || !(st.st_mode & 0100)) return false;
    for (const Item& item : itemsIn(top, ""))
        if (item.folder && item.name.ends_with(".xapp")) return true;
    return false;
}

[[nodiscard]] inline Commands builtAndRunBy(int top) {
    bool meson = false, cargo = false, make = false, package = false, go = false;
    std::string python;
    for (const Item& item : itemsIn(top, "")) {
        if (item.folder) continue;
        meson = meson || item.name == "meson.build", cargo = cargo || item.name == "Cargo.toml", go = go || item.name == "go.mod";
        make = make || item.name == "Makefile" || item.name == "makefile" || item.name == "GNUmakefile", package = package || item.name == "package.json";
        if (item.name == "main.py" || (python.empty() && item.name == "app.py")) python = item.name;
    }
    if (meson) {
        std::string text;
        (void)readText(top, "meson.build", text);
        const std::string program = programIn(text);
        return {"[ -d build ] || meson setup build && ninja -C build", program.empty() ? "" : "./build/" + program};
    }
    if (cargo) return {"cargo build", "cargo run"};
    if (go) return {"go build ./...", "go run ."};
    if (make) return {"make", ""};
    if (package) return {"npm run build", "npm start"};
    if (!python.empty()) return {"", "python3 " + python};
    return {};
}

[[nodiscard]] inline Commands commandsFor(int top) {
    Commands c = builtAndRunBy(top);
    if (installs(top)) c.install = "./bundle.sh";
    return c;
}

// What's asked of the desktop: the command, and a last line that says how it ended. Longer
// than the desktop takes (`most`): "".
[[nodiscard]] inline std::string wrapped(const std::string& command, const std::string& under = "", size_t most = 191) {
    // (`under`: the project is that folder of the one Code was given.)
    std::string in;
    for (const char c : under) in += c == '\'' ? std::string("'\\''") : std::string(1, c);
    std::string all = (under.empty() ? "" : "cd '" + in + "' || exit\n") + command + "\necho \"[ended $?]\"";
    return command.empty() || all.size() > most ? std::string() : all;
}
// How it ended, if that line is in `output`'s last part: 0 went well.
[[nodiscard]] inline int endedWith(std::string_view output) {
    const size_t at = output.rfind("[ended ");
    if (at == std::string_view::npos) return -1;
    int n = 0;
    size_t i = at + 7;
    if (i >= output.size() || !std::isdigit(static_cast<unsigned char>(output[i]))) return -1;
    for (; i < output.size() && std::isdigit(static_cast<unsigned char>(output[i])); ++i) n = n * 10 + (output[i] - '0');
    return i < output.size() && output[i] == ']' ? n : -1;
}

// The command for a terminal in the project, a folder in the one that was given: the person's
// own shell there. Empty: the desktop starts it, in the folder that was given.
[[nodiscard]] inline std::string shellIn(const std::string& under) {
    if (under.empty()) return {};
    std::string quoted = "'";
    for (const char c : under) quoted += c == '\'' ? std::string("'\\''") : std::string(1, c);
    return "cd " + quoted + "' && TERM=xterm-256color exec \"${SHELL:-/bin/sh}\"";
}

}  // namespace code
