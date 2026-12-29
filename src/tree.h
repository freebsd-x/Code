// The project's folders and files as the rows of a list: which folders are open, how deep each is.
#pragma once

#include "files.h"
#include "project.h"

#include <set>
#include <string>
#include <vector>

namespace code {

struct Entry {
    std::string path;        // from the project's top
    bool folder = false, open = false;
    int depth = 0;
    bool operator==(const Entry&) const = default;
};

class Tree {
public:
    // Read again from the disk: what's in the folders that are open.
    void read(int top) { rows_.clear(); add(top, "", 0); }
    [[nodiscard]] const std::vector<Entry>& rows() const { return rows_; }
    [[nodiscard]] bool isOpen(const std::string& folder) const { return open_.contains(folder); }
    void toggle(const std::string& folder) { if (!open_.erase(folder)) open_.insert(folder); }
    // The folders a file is in are open, so that its row is there.
    void openTo(const std::string& path) { for (std::string f = folderOf(path); !f.empty(); f = folderOf(f)) open_.insert(f); }
    // A folder has another name now: it stays open, and those in it.
    void renamed(const std::string& from, const std::string& to) {
        std::set<std::string> now;
        for (const auto& f : open_) now.insert(f == from ? to : f.starts_with(from + "/") ? to + f.substr(from.size()) : f);
        open_ = std::move(now);
    }
    void clear() { open_.clear(), rows_.clear(); }

private:
    void add(int top, const std::string& under, int depth) {
        if (depth > 32 || rows_.size() > 20000) return;
        for (const Item& item : itemsIn(top, under)) {
            Entry r{joined(under, item.name), item.folder, false, depth};
            r.open = item.folder && open_.contains(r.path);
            rows_.push_back(r);
            if (r.open) add(top, r.path, depth + 1);
        }
    }
    std::set<std::string> open_;
    std::vector<Entry> rows_;
};

}  // namespace code
