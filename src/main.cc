// Code: a code editor. A folder opened as a project, its files in tabs, found by name and by
// text, built and run from the window.
//
// The window is one Component: build() says what it shows for the state below, and setState()
// changes that. The editing field is kept in a member; there is one, and the tab shown has its
// text, caret and undo in it (Doc::kept has the others').
//
// The app is sandboxed. The folder is picked in the desktop's own chooser (media_folder.h),
// which hands over a descriptor good for that folder only, and Settings can take it back.
// What's built and run goes through runner.h.

#include "build_output.h"
#include "commands.h"
#include "cursors.h"
#include "edit_ops.h"
#include "examples.h"
#include "files.h"
#include "git.h"
#include "libraries.h"
#include "project.h"
#include "quick_open.h"
#include "runner.h"
#include "terminal_view.h"        // (the Terminal's)
#include "tree.h"
#include "shared/icons.h"

#include <xkit/app_settings.h>
#include <xkit/kept_aside.h>
#include <xkit/line_ends.h>
#include <xkit/application.h>
#include <xkit/component.h>
#include <xkit/dialog.h>
#include <xkit/list_view.h>
#include <xkit/media_folder.h>
#include <xkit/menu.h>
#include <xkit/syntax.h>
#include <xkit/translator.h>
#include <xkit/ui.h>
#include <shared/logger.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <deque>
#include <format>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <vector>

using namespace fbx::xkit;
using namespace fbx::xkit::ui;
using fbx::termview::TerminalWidget;
using fbx::shared::InputEventType;
using fbx::shared::InputMessage;
using fbx::xserver::UniqueFd;

namespace code {

namespace {

struct Doc {
    std::string path;                                 // from the project's top
    std::string saved;                                // what's on the disk, as far as we know
    Stamp stamp;                                      // the file as it was then
    bool edited = false, dropped = false;             // (dropped: "Don't Save" while closing)
    bool korean = false;                              // the file is in the older Korean encoding, and stays so
    bool dos = false;                                 // its lines end as Windows ends them, and stay so
    syntax::Language language = syntax::Language::None;
    std::string step = "    ";                        // of indent, as the file has it
    [[nodiscard]] bool isCode() const { return language != syntax::Language::None && language != syntax::Language::Markdown; }
    std::optional<std::string> before;                // as the last commit has it
    std::string before_of;                            // which commit was asked
    MultilineTextInputWidget::Session kept;           // while another tab shows
    Aside aside;                                      // its copy, while it isn't saved
};
using DocPtr = std::shared_ptr<Doc>;

constexpr size_t kMostOutput = 1u << 20;             // of what a build prints, the end is kept

std::string words(int error) { return std::strerror(error); }

}  // namespace

class Window : public Component {
public:
    Window() {
        editor_ = std::make_shared<MultilineTextInputWidget>();
        editor_->setFontSize(textSize(TextRole::Body));
        editor_->setAutofocus(true);                  // (the first file opened puts it in the window)
        editor_->setTabText("    ");
        editor_->setAutoIndent(true);
        editor_->setLineNumbers(true);
        editor_->setFolding(true);
        editor_->setWrap(false);
        editor_->setAccessibilityLabel(tr("The file's text"));
        editor_->setOnCaret([this](MultilineTextInputWidget::Caret) {
            if (!at_all_) others_.clear();            // (moved by itself: there's one again)
            setState([this] { markPlaces(); });
        });
        editor_->setOnTyping([this](char32_t c) { return typing(c); });
        editor_->setOnChanged([this](const std::string& text) {
            const DocPtr d = shown();
            if (!at_all_) others_.clear();
            if (!d) return;
            d->aside.touch();
            setState([&] { d->edited = text != d->saved; });
            markLines();
        });
        editor_scroll_ = std::make_shared<ScrollViewWidget>(editor_);
        editor_scroll_->setFlexGrow(1);
        editor_scroll_->setFills(true);

        output_ = std::make_shared<MultilineTextInputWidget>();
        output_->setReadOnly(true);
        output_->setFontSize(textSize(TextRole::Body));
        output_->setAccessibilityLabel(tr("What the build printed"));
        output_scroll_ = std::make_shared<ScrollViewWidget>(output_);
        output_scroll_->setFlexGrow(1);
        output_scroll_->setFills(true);

        runner_.printed = [this](std::string_view text) { heard(text); };
        runner_.ended = [this] { finished(); };
        shell_.started = [this](uint32_t session) {
            setState([&] {
                term_ = std::make_shared<TerminalWidget>(session);
                term_->setFlexGrow(1);
                term_->setAccessibilityLabel(tr("Terminal"));
                term_->takesKeyboard = [](TerminalWidget&) { return true; };
            });
        };
        shell_.printed = [this](std::string_view text) {
            if (term_) term_->appendOutput(reinterpret_cast<const uint8_t*>(text.data()), text.size());
        };
        shell_.ended = [this] { leaveShell(); };
        shell_.refused = [this] {
            leaveShell();
            say(tr("The desktop didn't start it. Open the folder again."), true);
        };
        runner_.refused = [this] { say(tr("The desktop didn't start it. Open the folder again."), true); };
        git_.printed = [this](std::string_view text) { git_said_ += text; };
        git_.ended = git_.refused = [this] { gitEnded(); };
        lib_.printed = [this](std::string_view text) { lib_said_ += text; };
        lib_.ended = lib_.refused = [this] { libraryEnded(); };
    }
    ~Window() override {
        stop_looking_ = true;
        if (looking_.joinable()) looking_.join();
    }

    // Once the window is there.
    void start() {
        (void)aside_.open("com.freebsdx.code");
        XApplication::setOnFrame([this] { keepUp(), keepAside(false); });
        XApplication::setOnEnding([this] {
            if (!closed_) return keepAside(true);
            for (const DocPtr& d : docs_) aside_.drop(d->aside);     // (each was asked about)
        });
        XBusClient* bus = XApplication::getBus();
        if (!bus) return;
        bus->OnBroadcast([this](const fbx::shared::XBusMessage& m) {
            if (MediaFolder::isRevoked(m)) return takenBack();
            runner_.heard(m), git_.heard(m), lib_.heard(m), shell_.heard(m);
        });
        // The SDK's examples: their folder is opened now, before the sandbox; read, and no more.
        const char* sdk = std::getenv("FBX_SDK_DIR");
        sdk_ = UniqueFd(::open(sdk && *sdk ? sdk : "/usr/local/share/freebsdx/sdk", O_RDONLY | O_DIRECTORY | O_CLOEXEC));
        setState([this] { examples_ = examplesIn(sdk_.get()); });
        AppSettings::load("under", [this](const std::string& v) { kept_under_ = v; });
        AppSettings::load("trusted", [this](const std::string& v) { setState([&] { trusted_ = v; }), lookAtGit(); });
        MediaFolder::open(*bus, [this](MediaFolder::Got g) {
            // (An example's copy is a folder in the one that was given: the same one again.)
            const size_t gap = kept_under_.find(' ');
            const bool same = gap != std::string::npos && kept_under_.substr(0, gap) == idOf(g.folder);
            gotFolder(std::move(g), same ? kept_under_.substr(gap + 1) : "");
        });
    }

    bool key(const InputMessage& e);
    void closeAsked();

private:
    void closing();

    // ── What isn't saved, kept aside for the next time if this one ends without asking ──
    void keepAside(bool all) {
        for (const DocPtr& d : docs_) {
            if (!d->edited) aside_.drop(d->aside);
            else if (all ? d->aside.due : d->aside.isDue()) (void)aside_.keep(d->aside, {d->path, folder_, noteOf(*d), textOf(d)});
        }
        aside_.settle();
    }
    // The file as it was when it was read, so that saving asks if it's another by now.
    [[nodiscard]] static std::string noteOf(const Doc& d) {
        return std::format("{} {} {} {} {} {}", d.korean ? 1 : 0, d.dos ? 1 : 0, d.stamp.size, d.stamp.seconds, d.stamp.part, static_cast<unsigned long long>(d.stamp.file));
    }
    // This project's, each in its file's tab, not saved still. (By its name in the folder that
    // was given, as any other: never out of it.)
    void bringBack() {
        auto lost = aside_.take([this](const Unsaved& u) { return u.place == folder_ && !u.name.empty(); });
        if (lost.empty()) return;
        size_t back = 0;
        for (auto& l : lost) {
            open(l.unsaved.name);
            DocPtr d = shown();
            if (!d || d->path != l.unsaved.name) {               // it's gone from the folder: saving makes it again
                d = std::make_shared<Doc>();
                d->path = l.unsaved.name;
                d->language = syntax::languageOf(d->path, l.unsaved.text);
                d->step = indentStep(l.unsaved.text, d->path);
                docs_.push_back(d);
                show(docs_.size() - 1);
            } else if (d->edited) {
                aside_.drop(l.aside);                            // (a second copy of it: the first is there)
                continue;
            }
            int korean = 0, dos = 0;
            Stamp was;
            unsigned long long file = 0;
            if (std::sscanf(l.unsaved.note.c_str(), "%d %d %lld %lld %lld %llu", &korean, &dos, &was.size, &was.seconds, &was.part, &file) == 6) {
                was.file = static_cast<ino_t>(file);
                d->korean = korean, d->dos = dos;
                if (d->stamp.size >= 0) d->stamp = was;
            }
            MultilineTextInputWidget::Session s;
            s.edit.text = std::move(l.unsaved.text);
            (void)editor_->swapSession(std::move(s));
            d->aside = std::move(l.aside);
            setState([&] { d->edited = editor_->text() != d->saved; });
            markLines();
            ++back;
        }
        if (back) say(tr("Text that wasn't saved the last time is back. Save it to keep it."));
    }
    // ── The state ──
    KeptAside aside_;
    bool closed_ = false;                             // by the person: each file was asked about
    bool reopening_ = false;                          // the last time's tabs, coming back: not kept meanwhile
    UniqueFd top_;                                    // the project's folder
    std::string folder_;                              // its path, to show
    std::string under_;                               // which folder it is of the one given; "" : that one
    std::string kept_under_;                          // as kept: the given one's id, a space, and it
    UniqueFd sdk_;                                    // the SDK's folder, for the examples
    std::vector<Example> examples_;
    bool listing_ = false;                            // the examples are shown, with a project open
    Tree tree_;
    std::vector<DocPtr> docs_;
    size_t active_ = 0;
    DocPtr in_field_;                                 // whose text the field has
    std::vector<std::string> files_;                  // every file's path, for "open by name"
    enum class Side { Files, Find, Changes } side_ = Side::Files;
    std::string wanted_;                              // the text to find in every file
    std::vector<Hit> hits_;
    bool searched_ = false;
    bool quick_ = false;                              // the "open by name" list is there
    std::string quick_text_;
    enum class Naming { None, File, Folder, Rename } naming_ = Naming::None;
    std::string naming_in_, new_name_;                // the folder it goes in (Rename: what's renamed)
    bool panel_ = false;                              // the build's panel below
    int panel_shows_ = 0;                             // 0 the output, 1 the problems, 2 a terminal
    std::shared_ptr<TerminalWidget> term_;            // its view, while its shell runs
    Commands commands_;
    bool installing_ = false;
    std::string app_name_;                            // of the new app
    std::vector<Problem> problems_;
    std::string doing_;                               // "Building", "Running", or how it went
    bool failed_ = false;
    std::string note_;
    bool note_bad_ = false;
    std::string trusted_;                             // folders whose build may run, by their hashes

    std::vector<Span> others_;                        // cursors but the field's own
    bool at_all_ = false;                             // the field is changed for all of them now
    bool whole_words_ = true;

    // Git's: one command after another, beside a build.
    struct GitJob { std::string command; std::function<void(const std::string&)> done; bool status = false; };
    Runner git_;
    std::deque<GitJob> git_jobs_;
    std::optional<GitJob> git_job_;                   // the one that's running
    std::string git_said_;
    std::optional<git::Status> changes_;              // nothing: not a repository, or not asked yet
    bool git_asked_ = false, committing_ = false;
    std::set<std::string> left_out_;                  // of the next commit
    std::string message_;

    // The project's libraries, a page of its own.
    bool libraries_ = false;
    Runner lib_;
    std::string lib_said_, lib_doing_, lib_wanted_;
    std::vector<std::pair<std::string, std::string>> newer_;    // the libraries that have a newer version, and which
    std::function<void(const std::string&)> lib_done_;
    std::vector<std::string> lib_names_;              // Meson's public list
    std::vector<lib::Had> had_;
    std::string chosen_;                              // of had_, to be added: not in the app yet
    std::shared_ptr<TextInputWidget> lib_field_;

    std::shared_ptr<MultilineTextInputWidget> editor_, output_;
    std::shared_ptr<ScrollViewWidget> editor_scroll_, output_scroll_;
    std::shared_ptr<TextInputWidget> quick_field_, name_field_, find_field_, app_field_, message_field_;
    Runner runner_, shell_;
    std::thread looking_;
    std::chrono::steady_clock::time_point kept_up_{};
    std::atomic<bool> stop_looking_{false};

    [[nodiscard]] DocPtr shown() const { return active_ < docs_.size() ? docs_[active_] : nullptr; }
    [[nodiscard]] const std::string& textOf(const DocPtr& d) const { return d == in_field_ ? editor_->text() : d->kept.edit.text; }
    void say(std::string text, bool bad = false) {
        setState([&] { note_ = std::move(text), note_bad_ = bad; });
    }

    // ── The folder ──
    void choose() {
        XBusClient* bus = XApplication::getBus();
        if (!bus) return;
        for (const auto& d : docs_)
            if (d->edited) return say(tr("Save or close the changed files first."), true);
        MediaFolder::choose(*bus, [this](MediaFolder::Got g) { gotFolder(std::move(g)); });
    }
    // A copy of it, in a new folder of the one the person picks; then that's the project.
    // With a name: a new app of that name, from the starter.
    void newApp(const char* starter) {
        if (!xpkg_new::whyNot(app_name_).empty()) return say(tr("An app's name begins with a letter and has only letters and digits, 32 at most."), true);
        for (const Example& e : examples_)
            if (e.folder == starter) return openExample(e, app_name_);
    }
    // A button for a new app from that starter, if the SDK has it.
    Child starter(const char* says, const char* folder) {
        return when(std::ranges::any_of(examples_, [&](const Example& e) { return e.folder == folder; }),
                    Button(tr(says), [this, folder] { newApp(folder); }).padding(8));
    }
    void openExample(const Example& e, const std::string& name = "") {
        XBusClient* bus = XApplication::getBus();
        if (!bus) return;
        for (const auto& d : docs_)
            if (d->edited) return say(tr("Save or close the changed files first."), true);
        const std::string called = name.empty() ? e.name : name;
        say(trf("Choose where the new folder for {0} goes.", {called}));
        MediaFolder::choose(*bus, [this, e, name, called](MediaFolder::Got g) {
            if (!g.fd) return gotFolder(std::move(g));
            const std::string copy = copyExample(sdk_.get(), e, g.fd.get(), name);
            const int error = errno;
            gotFolder(std::move(g), copy);
            if (copy.empty()) return say(error == EEXIST ? trf("There is a {0} already.", {called}) : trf("Couldn't copy {0}: {1}", {called, words(error)}), true);
            setState([this] { app_name_.clear(), app_field_ = nullptr; });
            for (const char* first : {"src/main.cc", "README.md"})
                if (stampOf(top_.get(), first).size >= 0) return open(first);
        });
    }
    void gotFolder(MediaFolder::Got g, const std::string& under = "") {
        if (g.cancelled) return;
        if (!g.fd) {
            if (!g.error.empty()) say(tr(g.error), true);
            return;
        }
        forget();
        setState([&] {
            top_ = std::move(g.fd), folder_ = g.folder, under_.clear();
            // (Good for what's in it only, as the one it's opened from.)
            if (UniqueFd in(under.empty() ? -1 : ::openat(top_.get(), under.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)); in)
                top_ = std::move(in), folder_ += "/" + under, under_ = under;
            AppSettings::save("under", under_.empty() ? "" : idOf(g.folder) + " " + under_);
            commands_ = commandsFor(top_.get());
            tree_.read(top_.get());
            note_.clear();
        });
        XApplication::setTitle(nameOf(folder_) + " — " + tr("Code"));
        AppSettings::load("build." + folderId(), [this](const std::string& v) { setState([&] { commands_.build = v; }); });
        AppSettings::load("run." + folderId(), [this](const std::string& v) { setState([&] { commands_.run = v; }); });
        lookAt([this](int top) {
            std::vector<std::string> all;
            filesIn(top, "", all, 20000, &stop_looking_);
            XApplication::post([this, all = std::move(all)]() mutable { setState([&] { files_ = std::move(all); }); });
        });
        for (const char* f : {git::kMessage, git::kToAdd, git::kFiles}) (void)::unlinkat(top_.get(), f, 0);   // (a commit cut short)
        lookAtGit();
        LOG_INFO("Code: opened a folder");
        reopening_ = true;                                // (what bringBack shows isn't the list to keep)
        bringBack();
        reopenTabs();
    }
    // ── Its tabs, back where they were (the folder's own, the last one opened) ──
    // One setting a file (a setting has 215 bytes, and an app 64 of them), and "tabs" says
    // whose they are, which was in front and how many.
    static constexpr size_t kTabsKept = 12;
    void keepTabs() {
        if (reopening_ || folder_.empty()) return;
        size_t n = 0, front = 0;
        for (size_t i = 0; i < docs_.size() && n < kTabsKept; ++i) {
            const std::string& p = docs_[i]->path;
            if (p.empty() || p.size() > 215 || std::ranges::any_of(p, [](unsigned char c) { return c < 0x20 || c == 0x7f; })) continue;
            if (i == active_) front = n;
            AppSettings::save("tab." + std::to_string(n++), p);
        }
        for (size_t i = n; i < kTabsKept; ++i) AppSettings::save("tab." + std::to_string(i), "");
        AppSettings::save("tabs", n == 0 ? std::string() : std::format("{} {} {}", folderId(), front, n));
    }
    void reopenTabs() {
        AppSettings::load("tabs", [this, id = folderId()](const std::string& v) {
            char whose[16] = {};
            unsigned front = 0, n = 0;
            if (std::sscanf(v.c_str(), "%15s %u %u", whose, &front, &n) != 3 || whose != id || n == 0 || n > kTabsKept || front >= n) {
                reopening_ = false;
                return;
            }
            auto paths = std::make_shared<std::vector<std::string>>(n);
            auto left = std::make_shared<unsigned>(n);
            for (unsigned i = 0; i < n; ++i) {
                const auto one = [this, paths, left, front, id] { if (--*left == 0) reopened(*paths, front, id); };
                AppSettings::load("tab." + std::to_string(i), [paths, i, one](const std::string& p) { (*paths)[i] = p, one(); }, one);
            }
        }, [this] { reopening_ = false; });
    }
    void reopened(const std::vector<std::string>& paths, unsigned front, const std::string& id) {
        reopening_ = false;
        if (id != folderId() || !top_) return;            // (another folder by now)
        const auto open_now = [this](const std::string& p) { return std::ranges::any_of(docs_, [&](const DocPtr& d) { return d->path == p; }); };
        std::vector<std::string> gone;
        const size_t was = docs_.size();
        reopening_ = true;
        for (const auto& p : paths) {
            if (p.empty() || open_now(p)) continue;        // (one not saved is back already)
            if (p.find("..") != std::string::npos || p.front() == '/' || stampOf(top_.get(), p).size < 0) { gone.push_back(nameOf(p)); continue; }
            open(p);
        }
        reopening_ = false;
        for (size_t i = 0; i < docs_.size(); ++i)
            if (front < paths.size() && docs_[i]->path == paths[front]) { show(i); break; }
        if (gone.size() == 1) say(trf("{0} isn't there any more, so it wasn't opened again.", {gone.front()}));
        else if (gone.size() > 1) say(trf("{0} files that were open aren't there any more.", {std::to_string(gone.size())}));
        if (docs_.size() > was) LOG_INFO("Code: {} tabs back", docs_.size() - was);
        keepTabs();
    }
    void forget() {
        endLooking();
        git_jobs_.clear(), git_job_.reset();
        lib_done_ = nullptr;
        if (XBusClient* bus = XApplication::getBus()) git_.stop(*bus), lib_.stop(*bus), shell_.stop(*bus);
        for (const DocPtr& d : docs_) aside_.drop(d->aside);
        setState([this] {
            docs_.clear(), active_ = 0, in_field_ = nullptr, tree_.clear(), files_.clear(), hits_.clear(), searched_ = false;
            quick_ = false, naming_ = Naming::None, panel_ = false, problems_.clear(), doing_.clear(), failed_ = false;
            top_ = UniqueFd(), folder_.clear(), listing_ = libraries_ = false;
            had_.clear(), newer_.clear(), chosen_.clear(), lib_doing_.clear();
            changes_.reset(), git_asked_ = committing_ = false, left_out_.clear(), message_.clear(), message_field_ = nullptr;
        });
        (void)editor_->swapSession({});
        editor_->setLineMarks({});
        output_->setText("");
        XApplication::setTitle(tr("Code"));
    }
    // In Settings. What isn't saved stays on the screen to be copied; nothing can be written any more.
    void takenBack() {
        endLooking();
        setState([this] {
            top_ = UniqueFd();
            tree_.clear(), files_.clear(), quick_ = false, naming_ = Naming::None;
            git_jobs_.clear(), changes_.reset(), git_asked_ = libraries_ = false;
        });
        say(tr("The folder was taken back in Settings."), true);
    }
    // Its name in what Code remembers: paths don't fit there.
    [[nodiscard]] std::string folderId() const { return idOf(folder_); }
    [[nodiscard]] static std::string idOf(const std::string& folder) {
        uint32_t h = 2166136261u;
        for (const char c : folder) h = (h ^ static_cast<unsigned char>(c)) * 16777619u;
        char id[12];
        std::snprintf(id, sizeof id, "%08x", h);
        return id;
    }
    void endLooking() {
        stop_looking_ = true;
        if (looking_.joinable()) looking_.join();
        stop_looking_ = false;
    }
    // Reads many files, beside the window; the one before it is ended.
    void lookAt(std::function<void(int top)> work) {
        endLooking();
        const int top = ::openat(top_.get(), ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (top < 0) return;
        looking_ = std::thread([top, work = std::move(work)] {
            work(top);
            ::close(top);
        });
    }

    // ── The files ──
    [[nodiscard]] static size_t placeOf(const std::string& t, int line, int column) {
        size_t start = 0;
        for (int l = 1; l < line && start < t.size(); ++l) start = std::min(lineEnd(t, start) + 1, t.size());
        return std::min(start + static_cast<size_t>(std::max(column, 1) - 1), lineEnd(t, start));
    }
    void open(const std::string& path, int line = 0, int column = 1) {
        size_t at = 0;
        while (at < docs_.size() && docs_[at]->path != path) ++at;
        if (at == docs_.size()) {
            auto d = std::make_shared<Doc>();
            d->path = path;
            d->stamp = stampOf(top_.get(), path);
            if (!readShown(top_.get(), path, d->saved, &d->korean)) return say(trf("{0} can't be shown as text.", {nameOf(path)}), true);
            d->dos = takeDosEnds(d->saved);
            d->kept.edit.text = d->saved;
            // (The first file's field isn't in the window yet, to be told by select() below.)
            if (line > 0) d->kept.edit.anchor = d->kept.edit.cursor = placeOf(d->saved, line, column);
            d->language = syntax::languageOf(path, d->saved);
            d->step = indentStep(d->saved, path);
            if (d->korean) say(trf("{0} is in the older Korean encoding (EUC-KR), and is saved in it", {nameOf(path)}));
            docs_.push_back(std::move(d));
        }
        show(at);
        if (line > 0) {
            const size_t caret = placeOf(editor_->text(), line, column);
            editor_->select(caret, caret);
        }
        toText();
    }
    // The keyboard goes to the text: after the window has it (the first file opened puts it there).
    void toText() { XApplication::post([this] { if (shown()) editor_->focus(); }); }
    void show(size_t at) {
        if (at >= docs_.size()) return;
        setState([&] {
            const DocPtr next = docs_[at];
            if (next != in_field_) {
                auto before = editor_->swapSession(std::move(next->kept));
                next->kept = {};
                if (in_field_) in_field_->kept = std::move(before);
                in_field_ = next;
            }
            active_ = at, quick_ = false, listing_ = libraries_ = false;
            editor_->setTabText(next->step);
            others_.clear(), markPlaces();
            tree_.openTo(docs_[at]->path);
            if (top_) tree_.read(top_.get());
        });
        colour();
        askBefore(shown()), markLines();
        keepTabs();
    }
    void colour() {
        const DocPtr d = shown();
        if (!d || d->language == syntax::Language::None) return editor_->setHighlighter(nullptr);
        editor_->setHighlighter([l = d->language](uint32_t state, std::string_view line, std::vector<TextSpan>& out) { return syntax::colour(l, state, line, out); });
    }
    void close(size_t at) {
        if (at >= docs_.size()) return;
        const DocPtr d = docs_[at];
        const auto remove = [this, d] {
            const auto it = std::find(docs_.begin(), docs_.end(), d);
            if (it == docs_.end()) return;
            const auto i = static_cast<size_t>(it - docs_.begin());
            aside_.drop(d->aside);
            if (docs_.size() == 1) {
                (void)editor_->swapSession({});
                setState([this] { docs_.clear(), active_ = 0, in_field_ = nullptr; });
                return keepTabs();
            }
            if (i == active_) show(i + 1 < docs_.size() ? i + 1 : i - 1);
            setState([&] {
                docs_.erase(docs_.begin() + static_cast<std::ptrdiff_t>(i));
                if (active_ > i) --active_;
            });
            keepTabs();
        };
        if (!d->edited) return remove();
        show(at);
        askToSave(d, remove, remove);
    }
    void askToSave(const DocPtr& d, std::function<void()> dropped, std::function<void()> saved) {
        Dialog::show(trf("Save changes to {0}?", {nameOf(d->path)}), tr("Your changes are lost if you don't save them."),
                     {{tr("Don't Save"), std::move(dropped)}, {tr("Cancel"), nullptr}, {tr("Save"), [this, d, saved] { save(d, saved); }, true}});
    }
    void save(const DocPtr& d, std::function<void()> then = nullptr) {
        if (!d) return;
        if (!top_) return say(tr("Open the folder again to save."), true);
        const auto write = [this, d, then] {
            const std::string text = textOf(d);
            std::string bytes = d->dos ? withDosEnds(text) : text;
            if (d->korean) {
                auto same = koreantext::written(bytes);
                if (!same) {
                    Dialog::show(trf("{0} can't hold everything you typed", {nameOf(d->path)}),
                                 tr("It's in the older Korean encoding (EUC-KR), which lacks some of these characters. Saved as UTF-8 it keeps them all, but older programs may not read it."),
                                 {{tr("Cancel"), nullptr}, {tr("Save as UTF-8"), [this, d, then] { d->korean = false, save(d, then); }, true}});
                    return;
                }
                bytes = std::move(*same);
            }
            if (!saveText(top_.get(), d->path, bytes)) return say(trf("Couldn't save {0}: {1}", {nameOf(d->path), words(errno)}), true);
            setState([&] { d->saved = text, d->edited = false, d->stamp = stampOf(top_.get(), d->path); });
            if (d->path == "meson.build") setState([this] { if (const Commands c = commandsFor(top_.get()); commands_.run.empty()) commands_.run = c.run; });
            say(trf("Saved {0}", {nameOf(d->path)}));
            lookAtGit();
            if (then) then();
        };
        if (stampOf(top_.get(), d->path) == d->stamp) return write();
        Dialog::show(trf("{0} was changed by another program", {nameOf(d->path)}), tr("Saving puts your text in place of what's in the file now."),
                     {{tr("Save anyway"), write}, {tr("Cancel"), nullptr, true}});
    }
    void saveAll() {
        for (const auto& d : docs_)
            if (d->edited) save(d);
    }

    // What other programs did to the project meanwhile (git, a tool in the terminal): a file
    // that's open and not edited here shows what's in it now, and new ones are in the list.
    // An edited one stays the person's: saving it asks.
    void keepUp() {
        const auto now = std::chrono::steady_clock::now();
        if (!top_ || now - kept_up_ < std::chrono::milliseconds(1500)) return;
        kept_up_ = now;
        if (naming_ != Naming::None || XApplication::getPointerCapture()) return;
        bool changed = false;
        for (const DocPtr& d : docs_) changed = readAgain(d) || changed;
        Tree tree = tree_;
        tree.read(top_.get());
        if (tree.rows() != tree_.rows()) setState([&] { tree_ = std::move(tree); }), changed = true;
        if (changed) lookAtGit();
    }
    bool readAgain(const DocPtr& d) {
        const Stamp stamp = stampOf(top_.get(), d->path);
        if (d->edited || stamp == d->stamp || stamp.size < 0) return false;
        // (Many empty a file, then write it: once it's been left alone for a moment.)
        const auto wrote = std::chrono::seconds(stamp.seconds) + std::chrono::nanoseconds(stamp.part);
        if (std::chrono::abs(std::chrono::system_clock::now().time_since_epoch() - wrote) < std::chrono::milliseconds(300)) return false;
        std::string text;
        bool korean = false;
        if (!readShown(top_.get(), d->path, text, &korean) || stampOf(top_.get(), d->path) != stamp) return false;   // (still being written: the next time)
        const bool dos = takeDosEnds(text);
        if (text != d->saved) {
            const bool shows = d == in_field_;
            auto it = shows ? editor_->swapSession({}) : std::move(d->kept);
            if (it.edit.text == d->saved) {                   // (else half a syllable was being typed: an edit)
                const std::string was = std::exchange(it.edit.text, text);
                const auto same = [&](size_t at) {            // the same line and column
                    at = std::min(at, was.size());
                    const size_t start = at ? was.rfind('\n', at - 1) + 1 : 0;   // (none: npos + 1)
                    const auto line = std::count(was.begin(), was.begin() + static_cast<std::ptrdiff_t>(start), '\n');
                    return placeOf(text, static_cast<int>(line) + 1, static_cast<int>(at - start) + 1);
                };
                it.edit.cursor = same(it.edit.cursor), it.edit.anchor = same(it.edit.anchor);
                d->saved = text;
            } else {
                d->edited = true;
            }
            if (shows) (void)editor_->swapSession(std::move(it));
            else d->kept = std::move(it);
            if (d->edited) return false;
            setState([this] { others_.clear(), markPlaces(); });
            if (shows) markLines();
            say(trf("{0} was changed by another program", {nameOf(d->path)}));
        }
        d->korean = korean, d->dos = dos;
        d->stamp = stamp;
        return true;
    }

    // ── New, rename, delete ──
    void askName(Naming what, const std::string& where) {
        name_field_ = nullptr;
        setState([&] {
            naming_ = what, naming_in_ = where, side_ = Side::Files;
            new_name_ = what == Naming::Rename ? nameOf(where) : "";
            if (what != Naming::Rename && !where.empty() && !tree_.isOpen(where)) tree_.toggle(where), tree_.read(top_.get());
        });
    }
    void named() {
        if (!top_) return;
        const std::string wrong = wrongName(new_name_);
        if (!wrong.empty()) return say(tr(wrong), true);
        const Naming what = naming_;
        const std::string path = joined(what == Naming::Rename ? folderOf(naming_in_) : naming_in_, new_name_);
        const bool ok = what == Naming::Rename ? path == naming_in_ || rename(top_.get(), naming_in_, path) : makeNew(top_.get(), path, what == Naming::Folder);
        if (!ok) return say(errno == EEXIST ? trf("There is a {0} already.", {new_name_}) : words(errno), true);
        setState([&] {
            if (what == Naming::Rename) {
                tree_.renamed(naming_in_, path);
                for (const auto& d : docs_)
                    if (d->path == naming_in_ || d->path.starts_with(naming_in_ + "/")) d->path = path + d->path.substr(naming_in_.size()), d->before_of.clear(), d->before.reset(), d->language = syntax::languageOf(d->path, textOf(d));
            }
            naming_ = Naming::None, note_.clear();
            tree_.read(top_.get());
        });
        listFiles(), lookAtGit(), markLines();
        if (what == Naming::Rename) colour();                 // (its name says which language it is)
        if (what == Naming::File) open(path);
    }
    void remove(const Entry& row) {
        Dialog::show(trf("Delete {0}?", {nameOf(row.path)}), tr(row.folder ? "The folder and everything in it is deleted. This can't be undone." : "The file is deleted. This can't be undone."),
                     {{tr("Cancel"), nullptr, true}, {tr("Delete"), [this, row] {
                         if (!top_) return;
                         if (!removeAll(top_.get(), row.path)) say(trf("Couldn't delete {0}: {1}", {nameOf(row.path), words(errno)}), true);
                         for (size_t i = docs_.size(); i-- > 0;)
                             if ((docs_[i]->path == row.path || docs_[i]->path.starts_with(row.path + "/")) && stampOf(top_.get(), docs_[i]->path).size < 0) docs_[i]->edited = false, close(i);   // (one that couldn't be deleted stays)
                         setState([this] { tree_.read(top_.get()); });
                         listFiles(), lookAtGit();
                     }}});
    }
    void listFiles() {
        lookAt([this](int top) {
            std::vector<std::string> all;
            filesIn(top, "", all, 20000, &stop_looking_);
            XApplication::post([this, all = std::move(all)]() mutable { setState([&] { files_ = std::move(all); }); });
        });
    }

    // ── Text in every file ──
    void find() {
        if (!top_ || wanted_.empty()) return;
        lookAt([this, wanted = Wanted{wanted_}](int top) {
            auto hits = findInProject(top, wanted, 2000, &stop_looking_);
            if (stop_looking_) return;
            XApplication::post([this, hits = std::move(hits)]() mutable { setState([&] { hits_ = std::move(hits), searched_ = true; }); });
        });
    }

    // ── Building and running ──
    enum class Task { Build, Run, Install };
    void run(Task task) {
        XBusClient* bus = XApplication::getBus();
        if (!bus || !top_ || runner_.running()) return;
        const std::string& last = task == Task::Build ? commands_.build : task == Task::Run ? commands_.run : commands_.install;
        const std::string command = task == Task::Build || commands_.build.empty() ? last : commands_.build + " && " + last;
        if (last.empty()) {
            setState([this] { panel_ = true; });
            return say(tr(task == Task::Build ? "Type the command that builds it, below." : "Type the command that runs it, below."), true);
        }
        const std::string whole = wrapped(command, under_);
        if (whole.empty()) return say(tr("That command is too long."), true);
        const auto go = [this, bus, whole, task] {
            saveAll();
            setState([&] { panel_ = true, panel_shows_ = 0, problems_.clear(), failed_ = false, doing_ = tr(task == Task::Build ? "Building" : task == Task::Run ? "Running" : "Installing"); });
            installing_ = task == Task::Install;
            output_->setText("");
            say("");
            runner_.start(*bus, whole);
        };
        ifTrusted("Building and running it starts programs from this folder, which can do whatever you can. Reading and editing its files doesn't need this.", go);
    }
    // ── The terminal below: the person's own shell, in the project's folder ──
    void showPanel(int which) {
        XBusClient* bus = XApplication::getBus();
        setState([&] { panel_ = true, panel_shows_ = which; });
        if (which == 2 && bus && top_ && !shell_.running()) shell_.start(*bus, shellIn(under_), 80, 24);   // (as large as its view begins)
    }
    // It ended, or didn't start: the panel shows the output again, or goes.
    void leaveShell() {
        setState([this] {
            term_ = nullptr;
            if (panel_shows_ == 2) panel_shows_ = 0, panel_ = !output_->text().empty();
        });
        if (!docs_.empty()) toText();
    }
    [[nodiscard]] bool inShell() const {
        const auto at = XApplication::getFocusedElement();
        return term_ && at && at->sourceWidget() == term_;
    }
    // Ctrl+`: to the terminal; from there, back to the text.
    void toggleShell() {
        if (!top_) return;
        if (inShell()) {
            setState([this] { panel_ = false; });
            if (!docs_.empty()) toText();
            return;
        }
        showPanel(2);
        if (term_) XApplication::post([this] { if (term_) (void)XApplication::focusWidget(term_); });
    }
    // A build runs what the project's authors wrote, and Git what the folder's settings name:
    // asked once for each folder.
    [[nodiscard]] bool isTrusted() const { return trusted_.find(folderId()) != std::string::npos; }
    void ifTrusted(const char* why, std::function<void()> go) {
        if (isTrusted()) return go();
        Dialog::show(trf("Do you trust the authors of {0}?", {nameOf(folder_)}), tr(why),
                     {{tr("Cancel"), nullptr, true}, {tr("Trust and Go On"), [this, go = std::move(go)] {
                         setState([this] { trusted_ = (folderId() + " " + trusted_).substr(0, 207); });         // (the newest 23)
                         AppSettings::save("trusted", trusted_);
                         lookAtGit();
                         go();
                     }}});
    }
    void heard(std::string_view text) {
        std::string all = output_->text() + plain(text);
        if (all.size() > kMostOutput) all.erase(0, all.find('\n', all.size() - kMostOutput) + 1);
        output_->setText(std::move(all));
        setState([] {});
    }
    void finished() {
        const int how = endedWith(output_->text());
        Count count;
        auto problems = problemsIn(output_->text(), &count);
        setState([&] {
            problems_ = std::move(problems);
            failed_ = how != 0;
            doing_ = how == 0 ? tr("Done") : how < 0 ? tr("Stopped") : count.errors == 1 ? tr("Failed: 1 error") : count.errors > 0 ? trf("Failed: {0} errors", {std::to_string(count.errors)}) : trf("Failed ({0})", {std::to_string(how)});
            if (!problems_.empty() && how > 0) panel_shows_ = 1;
            if (top_) tree_.read(top_.get());
        });
        lookAtGit();
        if (std::exchange(installing_, false) && how == 0) say(tr("Installed. It's in the launcher when the desktop next starts."));
    }
    void openProblem(const Problem& p) {
        // As the compiler printed it: from the build's folder, or from the top; or its whole path.
        const bool whole = !folder_.empty() && p.file.starts_with(folder_ + "/");
        const std::string file = whole ? p.file.substr(folder_.size() + 1) : p.file;
        for (const char* from : {whole ? "" : "build", ""})
            if (const std::string path = placed(from, file); !path.empty() && stampOf(top_.get(), path).size >= 0) return open(path, p.line, p.column);
        say(trf("{0} isn't in this folder.", {p.file}), true);
    }

    // ── Git ──
    void askGit(GitJob job) {
        job.command = wrapped(job.command, under_);
        if (job.command.empty()) return;              // (a very long path: that file has no marks)
        git_jobs_.push_back(std::move(job));
        nextGit();
    }
    void nextGit() {
        XBusClient* bus = XApplication::getBus();
        if (!bus || git_job_ || git_.running() || git_jobs_.empty()) return;
        git_job_ = std::move(git_jobs_.front());
        git_jobs_.pop_front();
        git_said_.clear();
        git_.start(*bus, git_job_->command);
    }
    void gitEnded() {
        const auto job = std::exchange(git_job_, std::nullopt);   // (none: its folder was closed)
        const std::string said = std::exchange(git_said_, {});
        if (job) job->done(said);
        nextGit();
    }
    void lookAtGit() {
        if (!top_ || !isTrusted()) return;
        for (const GitJob& j : git_jobs_) if (j.status) return;
        askGit({git::statusCommand(), [this](const std::string& said) {
            setState([&] {
                changes_ = git::statusIn(said), git_asked_ = true;
                if (!changes_) return;
                std::erase_if(left_out_, [this](const std::string& p) { return std::none_of(changes_->changes.begin(), changes_->changes.end(), [&](const git::Change& c) { return c.path == p; }); });
            });
            askBefore(shown()), markLines();
        }, true});
    }
    // The file as the last commit has it: asked again when there's another commit.
    void askBefore(const DocPtr& d) {
        if (!d || !changes_ || !top_ || d->before_of == changes_->head) return;
        d->before_of = changes_->head, d->before.reset();
        askGit({git::shownCommand(d->path), [this, d](const std::string& said) {
            d->before = git::shownIn(said);
            if (d->before) if (auto text = koreantext::read(*d->before)) d->before = std::move(*text);
            if (d->before) (void)takeDosEnds(*d->before);
            markLines();
        }});
    }
    void markLines() {
        const DocPtr d = shown();
        std::vector<MultilineTextInputWidget::MarkedLines> marks;
        if (d && d == in_field_ && d->before) {
            using Mark = MultilineTextInputWidget::LineMark;
            const std::string& text = editor_->text();
            const auto last = static_cast<uint32_t>(std::count(text.begin(), text.end(), '\n'));
            for (const git::LineChange& c : git::changedLines(*d->before, text)) {
                using K = git::LineChange::Kind;
                marks.push_back({std::min(c.line, last), c.lines, c.kind == K::Added ? Mark::Added : c.kind == K::Changed ? Mark::Changed : Mark::Removed});
            }
        }
        if (marks != editor_->lineMarks()) setState([&] { editor_->setLineMarks(std::move(marks)); });
    }
    void commit() {
        if (!top_ || !changes_ || committing_) return;
        if (message_.find_first_not_of(" \t") == std::string::npos) return say(tr("Write what changed first, in a line."), true);
        for (const auto& d : docs_)
            if (d->edited) return say(tr("Save or close the changed files first."), true);
        std::string add, all;
        size_t n = 0;
        for (const git::Change& c : changes_->changes) {
            if (left_out_.contains(c.path)) continue;
            if (c.kind == 'U') return say(trf("{0} was changed on two sides. Choose what it should say, then add it with Git.", {nameOf(c.path)}), true);
            all += git::listed(c.path), ++n;
            if (c.to_add) add += git::listed(c.path);
        }
        if (n == 0) return say(tr("No file is chosen."), true);
        const auto clear = [this] { if (top_) for (const char* f : {git::kMessage, git::kToAdd, git::kFiles}) (void)::unlinkat(top_.get(), f, 0); };
        if (!saveText(top_.get(), git::kMessage, message_ + "\n") || !saveText(top_.get(), git::kToAdd, add) || !saveText(top_.get(), git::kFiles, all)) {
            const std::string why = words(errno);
            clear();
            return say(trf("Couldn't commit: {0}", {why}), true);
        }
        setState([this] { committing_ = true; });
        askGit({git::commitCommand(!add.empty()), [this, n, clear](const std::string& said) {
            clear();
            const bool ok = endedWith(said) == 0;
            setState([&] {
                committing_ = false;
                if (ok) { message_.clear(), message_field_ = nullptr; return; }
                if (!runner_.running()) output_->setText(plain(said)), panel_ = true, panel_shows_ = 0;
            });
            say(ok ? trf("Committed {0} files", {std::to_string(n)}) : tr("Git didn't commit it. What it said is below."), !ok);
            lookAtGit();
        }});
    }

    // ── Libraries ──
    // meson.build as it is now, and the program in it that gets the library.
    [[nodiscard]] std::string mesonBuild() const {
        std::string text;
        if (top_) (void)readText(top_.get(), "meson.build", text);
        return text;
    }
    // What the build stopped for want of, if it isn't a file of the project's own.
    [[nodiscard]] std::optional<Missing> missing() const {
        for (const Problem& p : problems_) {
            const auto m = missingIn(p);
            if (!m || lib::likelyName(m->name).empty()) continue;
            const auto own = [&](const std::string& f) { return f == m->name || f.ends_with("/" + m->name); };
            if (!m->header || std::none_of(files_.begin(), files_.end(), own)) return m;
        }
        return std::nullopt;
    }
    void showLibraries(const std::string& wanted = "") {
        if (!top_) return;
        lib_wanted_ = wanted;
        ifTrusted("Libraries are fetched by Meson, and a library's own build runs with your app's. Reading and editing its files doesn't need this.", [this] {
            lib_field_ = nullptr;
            setState([this] { libraries_ = true, listing_ = quick_ = false; });
            lookAtLibraries();
            if (lib_names_.empty()) askMeson(lib::listCommand(), tr("Getting the list…"), [this](const std::string& said) {
                auto names = endedWith(said) == 0 ? lib::namesIn(plain(said)) : std::vector<std::string>();
                if (names.empty()) say(tr("Couldn't get the list. Is the computer online, and is Meson installed?"), true);
                setState([&] { lib_names_ = std::move(names); });
                lookForNewer();
            });
            else lookForNewer();
        });
    }
    // Which of the project's libraries have a newer version. (Offline there's no answer, and nothing is said.)
    void lookForNewer() {
        if (std::none_of(had_.begin(), had_.end(), [](const lib::Had& h) { return h.here; })) return;
        askMeson(lib::statusCommand(), tr("Looking for newer versions…"), [this](const std::string& said) {
            setState([&] { newer_ = lib::newerIn(plain(said)); });
        });
    }
    [[nodiscard]] std::string newerThan(const lib::Had& had) const {
        for (const auto& [name, version] : newer_)
            if (name == had.name && had.here && version != had.wrap.version) return version;
        return {};
    }
    // The new one's source beside the old one's, which goes when the new one is there; else all's as it was.
    void updateLibrary(const lib::Had& had) {
        const std::string wrap = "subprojects/" + had.name + ".wrap", old = "subprojects/" + had.wrap.folder;
        std::string was;
        if (!top_ || lib_.running() || !readText(top_.get(), wrap, was)) return;
        const std::vector<Item> before = itemsIn(top_.get(), "subprojects");
        askMeson(lib::updateCommand(had.name), trf("Getting {0}…", {had.name}), [this, had, wrap, old, was, before](const std::string& said) {
            const std::string meson = mesonBuild();
            const auto now = top_ ? lib::readHad(top_.get(), had.name, meson, programIn(meson)) : std::nullopt;
            const bool moved = now && now->wrap.folder != had.wrap.folder;
            if (endedWith(said) != 0 || !now || !now->here) {
                // (What came of the new one, an empty folder too; not one that was there before.)
                if (moved && std::none_of(before.begin(), before.end(), [&](const Item& i) { return i.name == now->wrap.folder; }))
                    (void)removeAll(top_.get(), "subprojects/" + now->wrap.folder);
                if (top_) (void)saveText(top_.get(), wrap, was);
                output_->setText(plain(said));
                lookAtLibraries();
                return say(trf("Couldn't get {0}.", {had.name}), true);
            }
            const bool shared = std::any_of(had_.begin(), had_.end(), [&](const lib::Had& h) { return h.name != had.name && h.wrap.folder == had.wrap.folder; });
            if (moved && !shared) (void)removeAll(top_.get(), old);
            lookAtLibraries(), listFiles(), lookAtGit();
            if (now->licence.name != had.licence.name) say(trf("{0} is updated. Its licence is another one now: {1}", {had.name, now->licence.name.empty() ? tr("not known") : now->licence.name}), true);
            else say(trf("{0} is updated. Build the app to use it.", {had.name}));
        });
    }
    void lookAtLibraries() {
        if (!top_) return;
        const std::string meson = mesonBuild();
        setState([&] {
            had_ = lib::allHad(top_.get(), meson, programIn(meson));
            if (std::none_of(had_.begin(), had_.end(), [this](const lib::Had& h) { return h.name == chosen_ && !h.used; })) chosen_.clear();
            tree_.read(top_.get());
        });
    }
    void askMeson(const std::string& command, std::string doing, std::function<void(const std::string&)> done) {
        XBusClient* bus = XApplication::getBus();
        const std::string whole = wrapped(command, under_);
        if (!bus || !top_ || lib_.running()) return;
        if (whole.empty()) return say(tr("That command is too long."), true);
        lib_said_.clear(), lib_done_ = std::move(done);
        setState([&] { lib_doing_ = std::move(doing); });
        say("");
        lib_.start(*bus, whole);
    }
    void libraryEnded() {
        const std::string said = std::exchange(lib_said_, {});
        const auto done = std::exchange(lib_done_, nullptr);      // (none: its folder was closed)
        setState([this] { lib_doing_.clear(); });
        if (done) done(said);
    }
    // Its source comes into subprojects/, to be looked at; the app doesn't have it yet.
    void getLibrary(const std::string& name) {
        if (lib_.running()) return;
        if (std::any_of(had_.begin(), had_.end(), [&](const lib::Had& h) { return h.name == name && h.here; })) return setState([&] { chosen_ = name; lookAtLibraries(); });
        // (Its .wrap without the source, as a project from Git has it: that one is what's fetched.)
        const bool wrap = stampOf(top_.get(), "subprojects/" + name + ".wrap").size >= 0;
        askMeson(wrap ? "meson subprojects download " + name : lib::getCommand(name), trf("Getting {0}…", {name}), [this, name, wrap](const std::string& said) {
            const std::string meson = mesonBuild();
            const auto had = top_ ? lib::readHad(top_.get(), name, meson, programIn(meson)) : std::nullopt;
            if (endedWith(said) != 0 || !had || !had->here) {
                if (!wrap) dropLibrary(name);
                output_->setText(plain(said));
                return say(trf("Couldn't get {0}.", {name}), true);
            }
            setState([&] { chosen_ = name; });
            lookAtLibraries();
        });
    }
    // Its files leave the project.
    void dropLibrary(const std::string& name) {
        if (!top_ || !lib::goodName(name)) return;
        const auto had = lib::readHad(top_.get(), name, "", "");
        const std::string source = had ? "subprojects/" + had->wrap.folder : "";
        // (Another library may have the same source.)
        const bool shared = had && std::any_of(had_.begin(), had_.end(), [&](const lib::Had& h) { return h.name != name && h.wrap.folder == had->wrap.folder; });
        if (had && had->here && !shared && !removeAll(top_.get(), source)) return say(trf("Couldn't delete {0}: {1}", {source, words(errno)}), true);
        (void)::unlinkat(top_.get(), ("subprojects/" + name + ".wrap").c_str(), 0);
        lookAtLibraries(), listFiles(), lookAtGit();
    }
    // meson.build with the change, written and then shown at it.
    bool changeMesonBuild(const std::string& now) {
        for (const auto& d : docs_)
            if (d->edited && d->path == "meson.build") { say(tr("Save or close the changed files first."), true); return false; }
        const std::string was = mesonBuild();
        if (!saveText(top_.get(), "meson.build", now)) { say(trf("Couldn't save {0}: {1}", {"meson.build", words(errno)}), true); return false; }
        for (size_t i = docs_.size(); i-- > 0;)
            if (docs_[i]->path == "meson.build") close(i);                    // (its tab has the text from before)
        size_t head = 0;
        while (head < std::min(was.size(), now.size()) && was[head] == now[head]) ++head;
        const int line = 1 + static_cast<int>(std::count(now.begin(), now.begin() + static_cast<std::ptrdiff_t>(head + (head < now.size() && now[head] == ','  ? 2 : 0)), '\n'));
        open("meson.build", line);
        lookAtGit();
        return true;
    }
    void addLibrary(const lib::Had& had) {
        const std::string meson = mesonBuild();
        const auto now = lib::with(meson, programIn(meson), had.wrap.provides.front());
        if (!now || !changeMesonBuild(*now)) return;
        setState([this] { chosen_.clear(); });
        lookAtLibraries();
        say(trf("{0} is in the app. Build it, then use its #include in your files.", {had.name}));
    }
    void takeOut(const lib::Had& had) {
        std::string meson = mesonBuild();
        const std::string program = programIn(meson);
        for (const std::string& p : had.wrap.provides) {
            if (!lib::uses(meson, program, p)) continue;
            const auto now = lib::without(meson, program, p);
            if (!now) { open("meson.build"); return say(trf("Take {0} out of meson.build yourself: it's written there in a way of its own.", {had.name}), true); }
            meson = *now;
        }
        Dialog::show(trf("Take {0} out of the app?", {had.name}), tr("Its line in meson.build and its files in the subprojects folder are removed. You can add it again."),
                     {{tr("Cancel"), nullptr, true}, {tr("Take Out"), [this, had, meson] {
                         if (!top_ || (had.used && !changeMesonBuild(meson))) return;
                         dropLibrary(had.name);
                         say(trf("{0} is out of the app.", {had.name}));
                     }}});
    }

    // ── Editing for code ──
    // Where the other cursors are; with one, the bracket at it and its partner.
    void markPlaces() {
        const auto caret = editor_->caret();
        if (!others_.empty()) {
            MultilineTextInputWidget::Marks marks;
            for (const Span& s : others_) marks.emplace_back(s.from(), s.to());
            return editor_->setMarks(std::move(marks));
        }
        const DocPtr d = shown();
        const auto [a, b] = d && d->isCode() && caret.cursor == caret.anchor ? bracketsAt(editor_->text(), caret.cursor) : std::pair{npos, npos};
        editor_->setMarks(b == npos ? MultilineTextInputWidget::Marks{} : MultilineTextInputWidget::Marks{{a, a + 1}, {b, b + 1}});
    }
    bool typing(char32_t c) {
        const DocPtr d = shown();
        if (d && !others_.empty()) return typingAtAll(c);
        if (c >= 0x80 || !d || !d->isCode()) return false;
        const auto caret = editor_->caret();
        const auto now = typed(editor_->text(), caret.anchor, caret.cursor, static_cast<char>(c), editor_->tabText());
        if (!now) return false;
        if (now->begin != now->end || !now->put.empty()) editor_->replaceRange(now->begin, now->end, now->put);
        editor_->select(now->anchor, now->caret);
        return true;
    }
    // Every cursor there is, the field's own last.
    [[nodiscard]] std::vector<Span> cursors() const {
        auto all = others_;
        all.push_back({editor_->caret().anchor, editor_->caret().cursor});
        return all;
    }
    void setCursors(std::vector<Span> all) {
        const Span own = all.back();
        all.pop_back();
        others_ = std::move(all);
        at_all_ = true;
        editor_->select(own.anchor, own.caret);
        at_all_ = false;
        setState([this] { markPlaces(); });
    }
    bool typingAtAll(char32_t c) {
        TypedAll now = typedAll(editor_->text(), cursors(), c, [](std::string_view t, size_t at) { return fbx::xkit::detail::charBefore(t, at); });
        at_all_ = true;
        if (now.begin != now.end || !now.put.empty()) editor_->replaceRange(now.begin, now.end, now.put);
        at_all_ = false;
        setCursors(std::move(now.spans));
        return true;
    }
    // The word at the caret selected; again, the next place it's at too. Or all of them.
    void alsoNext(bool all) {
        auto at = cursors();
        const std::string& t = editor_->text();
        if (at.back().from() == at.back().to()) {
            if (at.size() > 1) return;
            at.back() = wordAt(t, at.back().caret);
            whole_words_ = true;
            if (at.back().from() == at.back().to() || !all) return setCursors(std::move(at));
        } else if (at.size() == 1 && !(at.back() == wordAt(t, at.back().caret))) {
            whole_words_ = false;                     // (a part of one, or more than one: wherever that is)
        }
        do {
            const auto next = nextSame(t, at, whole_words_);
            if (!next) break;
            at.push_back(*next);
        } while (all && at.size() < 5000);
        const size_t n = at.size();
        setCursors(std::move(at));
        say(n > 1 ? trf("{0} places: what you type goes in each", {std::to_string(n)}) : tr("It's nowhere else in this file."));
    }
    void put(const Changed& now) {
        const std::string& was = editor_->text();
        // Only the part that's different is replaced: undo takes back that much.
        size_t head = 0, tail = 0;
        const size_t least = std::min(was.size(), now.text.size());
        while (head < least && was[head] == now.text[head]) ++head;
        while (tail < least - head && was[was.size() - 1 - tail] == now.text[now.text.size() - 1 - tail]) ++tail;
        if (head + tail < was.size() || head + tail < now.text.size())
            editor_->replaceRange(head, was.size() - tail, now.text.substr(head, now.text.size() - head - tail));
        editor_->select(now.from, now.to);
    }

    // ── What the window shows ──
    std::shared_ptr<Widget> build() override;
    std::shared_ptr<Widget> firstPage();
    std::shared_ptr<Widget> bar();
    std::shared_ptr<Widget> librariesPage();
    std::shared_ptr<Widget> chosenLibrary(const lib::Had& had);
    std::shared_ptr<Widget> sidePanel();
    std::shared_ptr<Widget> fileList();
    std::shared_ptr<Widget> findList();
    std::shared_ptr<Widget> changeList();
    std::shared_ptr<Widget> quickList();
    std::shared_ptr<Widget> buildPanel();
    std::shared_ptr<Widget> statusBar();

public:
    void showQuick() {
        if (!top_) return;
        quick_field_ = nullptr;
        setState([this] { quick_ = true, quick_text_.clear(); });
    }
    void showFind() {
        const auto c = editor_->caret();
        const size_t b = std::min(c.anchor, c.cursor), e = std::min(std::max(c.anchor, c.cursor), editor_->text().size());
        find_field_ = nullptr;
        setState([&] {
            side_ = Side::Find;
            if (e > b && e - b < 200 && editor_->text().find('\n', b) >= e) wanted_ = editor_->text().substr(b, e - b);
        });
        find();
    }
};

// ── The parts ─────────────────────────────────────────────────────────────────

std::shared_ptr<Widget> Window::bar() {
    const bool busy = runner_.running();
    const DocPtr d = shown();
    auto row = Row{
        Button(tr("Open Folder"), [this] { choose(); }).padding(8),
        Button(tr("Examples"), [this] { setState([this] { listing_ = !listing_; }); }).padding(8).enabled(!examples_.empty() && !folder_.empty()),
        Button(tr("Go to File"), [this] { showQuick(); }).padding(8).enabled(static_cast<bool>(top_)),
        when(top_ && stampOf(top_.get(), "meson.build").size >= 0,
             Button(tr("Libraries"), [this] { libraries_ ? setState([this] { libraries_ = false; }) : showLibraries(); }).padding(8)),
        Button(tr("Terminal"), [this] { panel_ && panel_shows_ == 2 ? setState([this] { panel_ = false; }) : showPanel(2); }).padding(8).enabled(static_cast<bool>(top_)),
        Button(tr("Save"), [this] { save(shown()); }).padding(8).enabled(d && d->edited),
        Fill(),
        Text(doing_).with([this](TextWidget& t) { t.setColor(failed_ ? ThemeRole::Danger : ThemeRole::TextSecondary); }),
        Button(tr("Build"), [this] { run(Task::Build); }).padding(8).enabled(top_ && !busy),
        Button(tr("Run"), [this] { run(Task::Run); }).padding(8).enabled(top_ && !busy),
        when(!commands_.install.empty(), Button(tr("Install"), [this] { run(Task::Install); }).padding(8).enabled(!busy)),
        Button(tr("Stop"), [this] {
            XBusClient* bus = XApplication::getBus();
            if (bus && runner_.running()) runner_.stop(*bus);
            else if (bus && committing_) git_.stop(*bus);
        }).padding(8).enabled(busy || committing_),
    }.gap(6).padding(8).cross(CrossAxisAlignment::Center);
    row->setBackgroundColor(ThemeRole::Surface);
    return row;
}

std::shared_ptr<Widget> Window::firstPage() {
    if (!app_field_) {
        app_field_ = std::make_shared<TextInputWidget>(app_name_);
        app_field_->setPlaceholder(tr("The new app's name"));
        app_field_->setPadding(8);
        app_field_->setFlexGrow(1);
        app_field_->setOnChanged([this](const std::string& t) { app_name_ = t; });
        app_field_->setOnSubmit([this](const std::string&) { newApp("template"); });
    }
    std::vector<std::vector<Example>> pairs;
    for (const Example& e : examples_) {
        if (pairs.empty() || pairs.back().size() == 2) pairs.emplace_back();
        pairs.back().push_back(e);
    }
    return Row{ Fill(), Column{
        Fill(),
        Text(tr("Code"), TextRole::LargeTitle),
        Text(tr("Open a folder to work in. Code reads and writes in that folder only."), TextRole::Body),
        Button(tr("Open Folder"), [this] { choose(); }).padding(12),
        when(!examples_.empty(), Column{
            Text(tr("Or make a new app"), TextRole::BodyStrong),
            Row{ app_field_, Button(tr("New App"), [this] { newApp("template"); }).padding(8) }.gap(6).size(420, 0).cross(CrossAxisAlignment::Center),
            Row{ starter("New Drawing App", "template-canvas"), starter("New Game", "template-game"), starter("New 3D App", "template-3d") }.gap(6),
        }.gap(12).padding(12).cross(CrossAxisAlignment::Center)),
        when(!examples_.empty(), Text(tr("Or start from an example, a small app to change"), TextRole::BodyStrong)),
        each(pairs, [this](const std::vector<Example>& two) {       // (two in a row: all in sight)
            return Row{ each(two, [this](const Example& e) {
                return Button(Column{ Text(e.name, TextRole::BodyStrong), Text(tr(e.what), TextRole::Caption) }.gap(2).cross(CrossAxisAlignment::Center), [this, e] { openExample(e); })
                    .padding(10).size(330, 0).label(e.name).key(e.folder);
            }) }.gap(8).key(two[0].folder);
        }),
        Fill(),
    }.gap(12).cross(CrossAxisAlignment::Center), Fill() }.grow();
}

// A text on as many lines as it needs.
static auto longText(std::string text, TextRole role = TextRole::Body) {
    return Text(std::move(text), role).with([](TextWidget& t) { t.setWrap(true); });
}

// What it is, what it asks, and the line that puts it in the app: shown before anything is written.
std::shared_ptr<Widget> Window::chosenLibrary(const lib::Had& had) {
    const std::string meson = mesonBuild(), program = programIn(meson);
    const auto now = lib::with(meson, program, had.wrap.provides.front());
    std::vector<std::string> lines;
    lib::eachLine(now ? lib::changedLines(meson, *now) : lib::asWritten(had.wrap.provides.front()), [&](std::string_view l) { lines.emplace_back(l); });
    auto card = Column{
        Text(had.name + "  " + had.wrap.version, TextRole::BodyStrong),
        Row{ Text(had.licence.name.empty() ? tr("Its licence isn't one Code knows. Read it first.") : trf("Licence: {0}", {had.licence.name}), TextRole::Body).grow(),
             when(!had.licence_file.empty(), Button(tr("Read It"), [this, had] { open(had.licence_file); }).padding(6)) }.gap(8).cross(CrossAxisAlignment::Center),
        when(had.licence.shares, Text(tr("This licence asks something of the apps the library goes into, such as giving out their source. Read it before you give your app to others."), TextRole::Body)
                                     .with([](TextWidget& t) { t.setColor(ThemeRole::Danger), t.setWrap(true); })),
        longText(tr(now ? "This is what changes in meson.build:" : "Your meson.build is written in a way of its own. Put this among the program's dependencies:"), TextRole::Caption),
        Column{ each(lines, [](const std::string& l) { return longText(l); }) }.gap(2),
        Text(tr("Its build runs with your rights, as your app's does."), TextRole::Caption),
        Row{ when(now.has_value(), Button(tr("Add to the App"), [this, had] { addLibrary(had); }).padding(8)),
             Button(tr("Don't Add"), [this, had] { setState([this] { chosen_.clear(); }); dropLibrary(had.name); }).padding(8) }.gap(8),
    }.gap(10).padding(14);
    card->setBackgroundColor(ThemeRole::SurfaceRaised);
    return card;
}

std::shared_ptr<Widget> Window::librariesPage() {
    if (!lib_field_) {
        lib_field_ = std::make_shared<TextInputWidget>(lib_wanted_);
        lib_field_->setPlaceholder(tr("Part of a library's name"));
        lib_field_->setPadding(8);
        lib_field_->setFlexGrow(1);
        lib_field_->setAutofocus(true);
        lib_field_->setOnChanged([this](const std::string& t) { setState([&] { lib_wanted_ = t; }); });
    }
    const bool busy = lib_.running();
    const auto found = std::make_shared<std::vector<std::string>>();
    std::string wanted;
    for (const char c : lib_wanted_) wanted += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    std::vector<ListRow> rows;
    for (const std::string& n : lib_names_) {
        std::string low;
        for (const char c : n) low += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (low.find(wanted) == std::string::npos) continue;
        ListRow row;
        row.text = n;
        rows.push_back(std::move(row)), found->push_back(n);
    }
    auto list = std::make_shared<ListViewWidget>();
    list->setRows(std::move(rows));
    list->setPlain(true);
    list->setAccessibilityLabel(tr("Libraries in Meson's list"));
    list->setOnOpen([this, found](size_t i) { if (i < found->size()) getLibrary((*found)[i]); });
    const auto chosen = std::find_if(had_.begin(), had_.end(), [this](const lib::Had& h) { return h.name == chosen_; });
    return Row{ Fill(), Column{
        Row{ Text(tr("Libraries"), TextRole::Title).grow(), Button(tr("Close"), [this] { setState([this] { libraries_ = false; }); toText(); }).padding(8) }.cross(CrossAxisAlignment::Center),
        longText(tr("A library is added to this project only. It goes inside your app, so whoever installs the app needs nothing more.")),
        when(!had_.empty(), Text(tr("In this project"), TextRole::BodyStrong)),
        each(had_, [this, busy](const lib::Had& h) {
            const std::string newer = newerThan(h);
            return Row{ Column{ Text(h.name, TextRole::Body),
                                Text(h.wrap.version + (h.licence.name.empty() ? "" : "  ·  " + h.licence.name) + (h.used ? "" : "  ·  " + tr("not in the app")) + (newer.empty() ? "" : "  ·  " + trf("newer: {0}", {newer})), TextRole::Caption) }.gap(2).grow(),
                        when(!newer.empty(), Button(tr("Update"), [this, h, newer] {
                            Dialog::show(trf("Update {0} to {1}?", {h.name, newer}), tr("If you changed files of the library itself, those changes are lost."),
                                         {{tr("Cancel"), nullptr, true}, {tr("Update"), [this, h] { updateLibrary(h); }}});
                        }).padding(6).enabled(!busy)),
                        when(!h.used, Button(tr("Look"), [this, h] { getLibrary(h.name); }).padding(6).enabled(!busy)),
                        Button(tr("Take Out"), [this, h] { takeOut(h); }).padding(6).enabled(!busy) }
                .gap(8).cross(CrossAxisAlignment::Center).key(h.name);
        }),
        chosen == had_.end() ? std::shared_ptr<Widget>(Column{
            Text(tr("Add a library"), TextRole::BodyStrong),
            Row{ lib_field_ },
            Text(!lib_doing_.empty() ? lib_doing_ : trf("Libraries found: {0}. Click one to see its licence before it's added.", {std::to_string(found->size())}), TextRole::Caption),
            Scroll(list).grow().key("libraries"),
        }.gap(8).grow()) : chosenLibrary(*chosen),
        when(chosen != had_.end(), Fill()),
    }.gap(12).padding(16).size(620, 0), Fill() }.grow();
}

std::shared_ptr<Widget> Window::fileList() {
    auto list = std::make_shared<ListViewWidget>();
    std::vector<ListRow> rows;
    const DocPtr d = shown();
    size_t current = ListViewWidget::kNone;
    for (const Entry& r : tree_.rows()) {
        ListRow row;
        row.text = std::string(static_cast<size_t>(r.depth) * 4, ' ') + (r.folder ? (r.open ? ICON_CHEVRON_DOWN "  " : ICON_CHEVRON_RIGHT "  ") : "   ") + nameOf(r.path);
        if (d && d->path == r.path) current = rows.size();
        rows.push_back(std::move(row));
    }
    list->setRows(std::move(rows));
    list->setPlain(true);
    list->setCurrent(current);
    list->setAccessibilityLabel(tr("The folder's files"));
    list->setOnOpen([this](size_t i) {
        if (i >= tree_.rows().size()) return;
        const Entry r = tree_.rows()[i];
        if (r.folder) setState([&] { tree_.toggle(r.path), tree_.read(top_.get()); });
        else open(r.path);
    });
    list->setOnMenu([this](size_t i, float x, float y) {
        if (i >= tree_.rows().size()) return;
        const Entry r = tree_.rows()[i];
        const std::string in = r.folder ? r.path : folderOf(r.path);
        Menu::showAt(x, y, {{tr("New File"), [this, in] { askName(Naming::File, in); }}, {tr("New Folder"), [this, in] { askName(Naming::Folder, in); }}, MenuItem::sep(),
                            {tr("Rename"), [this, r] { askName(Naming::Rename, r.path); }}, {tr("Delete"), [this, r] { remove(r); }}});
    });

    if (naming_ != Naming::None && !name_field_) {
        name_field_ = std::make_shared<TextInputWidget>(new_name_);
        name_field_->setPlaceholder(tr(naming_ == Naming::Folder ? "The folder's name" : "The file's name"));
        name_field_->setPadding(8);
        name_field_->setFlexGrow(1);
        name_field_->setAutofocus(true);
        name_field_->setOnChanged([this](const std::string& t) { new_name_ = t; });
        name_field_->setOnSubmit([this](const std::string&) { named(); });
    }
    return Column{
        Row{
            Text(nameOf(folder_), TextRole::BodyStrong).grow(),
            Button("+", [this] { askName(Naming::File, shown() ? folderOf(shown()->path) : ""); }).padding(6).label(tr("New File")),
        }.padding(8).cross(CrossAxisAlignment::Center),
        when(naming_ != Naming::None, Column{
            Row{ name_field_ },
            Row{ Button(tr("Cancel"), [this] { setState([this] { naming_ = Naming::None; }); }).padding(6),
                 Button(tr(naming_ == Naming::Rename ? "Rename" : "Create"), [this] { named(); }).padding(6) }.gap(6),
        }.gap(6).padding(8)),
        Scroll(list).grow().key("files"),
    }.grow();
}

std::shared_ptr<Widget> Window::findList() {
    if (!find_field_) {
        find_field_ = std::make_shared<TextInputWidget>(wanted_);
        find_field_->setPlaceholder(tr("Text to find in every file"));
        find_field_->setPadding(8);
        find_field_->setFlexGrow(1);
        find_field_->setAutofocus(true);
        find_field_->setOnChanged([this](const std::string& t) { wanted_ = t; });
        find_field_->setOnSubmit([this](const std::string&) { find(); });
    }
    auto list = std::make_shared<ListViewWidget>();
    std::vector<ListRow> rows;
    for (const Hit& h : hits_) {
        ListRow row;
        const size_t text = h.text.find_first_not_of(" \t");
        row.text = nameOf(h.path) + ":" + std::to_string(h.line) + "  " + (text == std::string::npos ? "" : h.text.substr(text));
        rows.push_back(std::move(row));
    }
    list->setRows(std::move(rows));
    list->setPlain(true);
    list->setAccessibilityLabel(tr("Where the text is"));
    list->setOnOpen([this](size_t i) { if (i < hits_.size()) { const Hit h = hits_[i]; open(h.path, h.line, h.column); } });
    return Column{
        Row{ find_field_ }.padding(8),
        when(searched_, Text(hits_.empty() ? tr("Not found") : trf("{0} found", {std::to_string(hits_.size())}), TextRole::Caption).margin(8)),
        Scroll(list).grow().key("hits"),
    }.grow();
}

std::shared_ptr<Widget> Window::changeList() {
    const auto note = [](std::string text) { return Text(std::move(text), TextRole::Caption).margin(8); };
    if (!isTrusted())
        return Column{ note(tr("With Git, the lines you change are marked and can be committed here.")),
                       Row{ Button(tr("Use Git Here"), [this] {
                           ifTrusted("A folder's own Git settings can start programs, which can do whatever you can. Reading and editing its files doesn't need this.", [] {});
                       }).padding(8) }.padding(8) }.grow();
    if (!git_asked_) return Column{ note(tr("Asking Git…")) }.grow();
    if (!changes_) return Column{ note(tr("This folder isn't kept with Git, or Git isn't installed.")) }.grow();
    if (!message_field_) {
        message_field_ = std::make_shared<TextInputWidget>(message_);
        message_field_->setPlaceholder(tr("What changed, in a line"));
        message_field_->setPadding(8);
        message_field_->setFlexGrow(1);
        message_field_->setOnChanged([this](const std::string& t) { message_ = t; });
        message_field_->setOnSubmit([this](const std::string&) { commit(); });
    }
    auto list = std::make_shared<ListViewWidget>();
    std::vector<ListRow> rows;
    const DocPtr d = shown();
    size_t current = ListViewWidget::kNone, in = 0;
    for (const git::Change& c : changes_->changes) {
        ListRow row;
        const bool out = left_out_.contains(c.path);
        in += !out;
        row.text = nameOf(c.path);
        row.detail = tr(c.kind == 'A' ? "New file" : c.kind == 'D' ? "Gone" : c.kind == 'U' ? "Two sides" : "Changed");
        row.button = out ? "+" : ICON_CHECK;
        row.dim = out;
        if (d && d->path == c.path) current = rows.size();
        rows.push_back(std::move(row));
    }
    const size_t many = rows.size();
    list->setRows(std::move(rows));
    list->setPlain(true);
    list->setCurrent(current);
    list->setAccessibilityLabel(tr("The files changed since the last commit"));
    list->setOnOpen([this](size_t i) {
        if (!changes_ || i >= changes_->changes.size()) return;
        const git::Change c = changes_->changes[i];
        if (c.kind == 'D') return say(trf("{0} was deleted.", {nameOf(c.path)}));
        open(c.path);
    });
    list->setOnButton([this](size_t i) {
        if (!changes_ || i >= changes_->changes.size()) return;
        const std::string path = changes_->changes[i].path;
        setState([&] { if (left_out_.erase(path) == 0) left_out_.insert(path); });
    });
    return Column{
        Row{ Text(changes_->branch.empty() ? tr("No branch") : changes_->branch, TextRole::BodyStrong).grow(),
             Button(ICON_REFRESH, [this] { lookAtGit(); }).padding(6).label(tr("Look again")) }.padding(8).cross(CrossAxisAlignment::Center),
        when(many > 0, Row{ message_field_ }.padding(8)),
        when(many > 0, Row{ Button(tr("Commit"), [this] { commit(); }).padding(8).enabled(!committing_ && in > 0),
                            Text(trf("{0} of {1} files", {std::to_string(in), std::to_string(many)}), TextRole::Caption) }.gap(8).padding(8).cross(CrossAxisAlignment::Center)),
        when(many == 0, note(tr("Nothing changed since the last commit."))),
        Scroll(list).grow().key("changes"),
    }.grow();
}

std::shared_ptr<Widget> Window::sidePanel() {
    auto which = std::make_shared<SegmentedControlWidget>(std::vector<std::string>{tr("Files"), tr("Find"), tr("Changes")}, static_cast<int>(side_), [this](int i) {
        setState([&] { side_ = static_cast<Side>(i); });
        if (side_ == Side::Changes) lookAtGit();
    }, 76.0f);
    auto side = Column{ Row{ of(which) }.padding(8), side_ == Side::Files ? fileList() : side_ == Side::Find ? findList() : changeList() };
    side->setBackgroundColor(ThemeRole::Surface);
    side->setFixedSize(250, 0);
    return side;
}

std::shared_ptr<Widget> Window::quickList() {
    if (!quick_field_) {
        quick_field_ = std::make_shared<TextInputWidget>("");
        quick_field_->setPlaceholder(tr("Part of a file's name"));
        quick_field_->setPadding(8);
        quick_field_->setAutofocus(true);
        quick_field_->setOnChanged([this](const std::string& t) { setState([&] { quick_text_ = t; }); });
        quick_field_->setOnSubmit([this](const std::string&) {
            if (const auto best = bestFits(quick_text_, files_, 1); !best.empty()) open(best[0].path);
        });
    }
    auto list = std::make_shared<ListViewWidget>();
    std::vector<ListRow> rows;
    const auto found = std::make_shared<std::vector<Found>>(bestFits(quick_text_, files_, 50));
    for (const Found& f : *found) {
        ListRow row;
        row.text = nameOf(f.path), row.detail = folderOf(f.path);
        rows.push_back(std::move(row));
    }
    list->setRows(std::move(rows));
    list->setPlain(true);
    list->setCurrent(0);
    list->setOnOpen([this, found](size_t i) { if (i < found->size()) open((*found)[i].path); });
    quick_field_->setFlexGrow(1);
    auto all = Column{ Row{ quick_field_ }, Scroll(list).size(0, 220).key("quick") }.gap(8).padding(10);
    all->setBackgroundColor(ThemeRole::SurfaceRaised);
    return all;
}

std::shared_ptr<Widget> Window::buildPanel() {
    auto which = std::make_shared<SegmentedControlWidget>(std::vector<std::string>{tr("Output"), trf("Problems ({0})", {std::to_string(problems_.size())}), tr("Terminal")}, panel_shows_,
                                                          [this](int i) { showPanel(i); }, 120.0f);
    const auto command = [this](const char* name, std::string& text, const char* label) {
        return Row{ Text(tr(label), TextRole::Caption),
                    Field(text, [this, name, &text](const std::string& t) { text = t, AppSettings::save(name + ("." + folderId()), t); }).padding(6).grow().label(tr(label)).key(name) }
            .gap(6).grow().cross(CrossAxisAlignment::Center);
    };
    std::shared_ptr<Widget> shows = output_scroll_;
    const auto lacks = missing();
    if (panel_shows_ == 1) {
        auto list = std::make_shared<ListViewWidget>();
        std::vector<ListRow> rows;
        for (const Problem& p : problems_) {
            ListRow row;
            row.text = (p.kind == Problem::Kind::Error ? ICON_CLOSE " " : p.kind == Problem::Kind::Warning ? "! " : "  ") + p.message;
            row.detail = nameOf(p.file) + ":" + std::to_string(p.line);
            rows.push_back(std::move(row));
        }
        list->setRows(std::move(rows));
        list->setPlain(true);
        list->setAccessibilityLabel(tr("The build's problems"));
        list->setOnOpen([this](size_t i) { if (i < problems_.size()) openProblem(Problem(problems_[i])); });
        shows = Scroll(list).grow().key("problems");
    } else if (panel_shows_ == 2) {
        shows = term_ ? std::shared_ptr<Widget>(term_) : std::shared_ptr<Widget>(Row{ Fill() }.grow());
    }
    auto all = Column{
        Row{ of(which), command("build", commands_.build, "Build"), command("run", commands_.run, "Run"),
             Button("×", [this] { setState([this] { panel_ = false; }); }).padding(6).label(tr("Close")) }.gap(10).padding(6).cross(CrossAxisAlignment::Center),
        lacks ? Child(Row{ Text(trf("{0} isn't here. Is it from a library?", {lacks->name})).grow(),
                           Button(tr("Find the Library"), [this, name = lib::likelyName(lacks->name)] { showLibraries(name); }).padding(6) }
                          .gap(10).padding(6).cross(CrossAxisAlignment::Center))
              : Child(nullptr),
        shows,
    };
    all->setBackgroundColor(ThemeRole::Surface);
    all->setFixedSize(0, panel_shows_ == 2 ? 300 : 230);
    return all;
}

std::shared_ptr<Widget> Window::statusBar() {
    const DocPtr d = shown();
    std::string where;
    if (d) {
        const std::string& t = editor_->text();
        const size_t at = std::min(editor_->caret().cursor, t.size());
        size_t column = 1;
        for (size_t i = lineStart(t, at); i < at; ++i) column += (static_cast<unsigned char>(t[i]) & 0xC0) != 0x80;
        where = trf("Ln {0}, Col {1}", {std::to_string(1 + std::count(t.begin(), t.begin() + static_cast<std::ptrdiff_t>(at), '\n')), std::to_string(column)});
    }
    auto row = Row{
        Text(note_, TextRole::Caption).grow().with([this](TextWidget& t) { t.setColor(note_bad_ ? ThemeRole::Danger : ThemeRole::TextSecondary); }),
        Text(where, TextRole::Caption), Text(d ? tr(syntax::nameOf(d->language)) : "", TextRole::Caption),
    }.gap(16).padding(6);
    row->setBackgroundColor(ThemeRole::Surface);
    return row;
}

std::shared_ptr<Widget> Window::build() {
    std::shared_ptr<Widget> middle;
    if (folder_.empty() || listing_) {
        middle = firstPage();
    } else if (libraries_) {
        middle = librariesPage();
    } else {
        std::vector<std::string> names;
        for (const auto& d : docs_) names.push_back((d->edited ? "* " : "") + nameOf(d->path));
        middle = Row{
            sidePanel(),
            Column{
                when(!docs_.empty(), of(std::make_shared<TabBarWidget>(names, static_cast<int>(active_), [this](int i) { show(static_cast<size_t>(i)), toText(); },
                                                                       [this](int i) { close(static_cast<size_t>(i)); }))),
                when(quick_, of(quickList())),
                docs_.empty() ? std::shared_ptr<Widget>(Row{ Fill(), Column{ Fill(), Text(tr("Choose a file, or press Ctrl+P and type its name."), TextRole::Body), Fill() }, Fill() }.grow())
                              : std::shared_ptr<Widget>(editor_scroll_),
                when(panel_, of(buildPanel())),
            }.grow(),
        }.grow();
    }
    auto all = Column{ bar(), middle, statusBar() };
    all->setBackgroundColor(ThemeRole::Background);
    return all;
}

bool Window::key(const InputMessage& e) {
    if (e.type_ != InputEventType::KeyPress || e.value_b_ == 0 || Dialog::isOpen()) return false;
    const bool ctrl = e.modifiers_ & 2, shift = e.modifiers_ & 1, alt = e.modifiers_ & 4;
    if (ctrl && !shift && !alt && e.value_a_ == 41) { toggleShell(); return true; }   // Ctrl+`
    if (inShell()) return false;                                                  // (all others are the shell's)
    const DocPtr d = shown();
    const auto edit = [&](const Changed& c) { put(c); return true; };
    const auto caret = editor_->caret();
    switch (e.value_a_) {
        case 1:                                                                       // Esc
            if (!others_.empty()) {
                setState([this] { others_.clear(), markPlaces(); });
                return true;
            }
            if (!quick_ && !listing_ && !libraries_ && naming_ == Naming::None) return false;
            setState([this] { quick_ = listing_ = libraries_ = false, naming_ = Naming::None; });
            toText();
            return true;
        case 25: if (!ctrl) return false; showQuick(); return true;                   // Ctrl+P
        case 31: if (!ctrl) return false; shift ? saveAll() : save(d); return true;   // Ctrl+S, with Shift all
        case 33: if (!ctrl || !shift) return false; showFind(); return true;          // Ctrl+Shift+F
        case 48: if (!ctrl || !shift) return false; run(Task::Build); return true;          // Ctrl+Shift+B
        case 32: if (!ctrl || shift || !d) return false; alsoNext(false); return true;     // Ctrl+D
        case 38: if (!ctrl || !shift || !d) return false; alsoNext(true); return true;     // Ctrl+Shift+L
        case 63: run(Task::Run); return true;                                              // F5
        case 17: if (!ctrl || !d) return false; close(active_); return true;          // Ctrl+W
        case 15: case 109: case 104: {                                                // Ctrl+Tab, Ctrl+Page Down and Up
            if (!ctrl || docs_.size() < 2) return false;
            const bool back = e.value_a_ == 104 || (e.value_a_ == 15 && shift);
            show((active_ + (back ? docs_.size() - 1 : 1)) % docs_.size());
            return true;
        }
        case 53: if (!ctrl || !d) return false; { const auto mark = commentPair(d->path); return edit(toggleComment(editor_->text(), caret.anchor, caret.cursor, mark.open, mark.close)); }   // Ctrl+/
        case 103: case 108: {                                                         // Alt+Up and Down, with Shift a copy
            if (!alt || !d) return false;
            const bool down = e.value_a_ == 108;
            return edit((shift ? copyLines : moveLines)(editor_->text(), caret.anchor, caret.cursor, down));
        }
        case 37: if (!ctrl || !shift || !d) return false; return edit(deleteLines(editor_->text(), caret.anchor, caret.cursor));               // Ctrl+Shift+K
        default: return false;
    }
}

// The window's close button. "Don't Save" said the last time, and then Cancel, isn't an answer
// now: the file may have been written in since.
void Window::closeAsked() {
    for (const auto& d : docs_) d->dropped = false;
    closing();
}
// Each file with changes is asked about, one after another.
void Window::closing() {
    for (const auto& d : docs_) {
        if (!d->edited || d->dropped) continue;
        show(static_cast<size_t>(std::find(docs_.begin(), docs_.end(), d) - docs_.begin()));
        askToSave(d, [this, d] { d->dropped = true; closing(); }, [this] { closing(); });
        return;
    }
    closed_ = true;
    XApplication::closeWindow();
}

}  // namespace code

int main() {
    fbx::shared::Logger::init("code");
    koreantext::prepare();
    auto window = std::make_shared<code::Window>();
    XApplication::setOnCloseRequest([window] { window->closeAsked(); });
    return XApplication::Run(window, "/tmp/freebsdx.sock", false, false, [window](XBusClient&) {
        XApplication::setTitle(tr("Code"));
        XApplication::setOnShortcut([window](const InputMessage& e) { return window->key(e); });
        window->start();
    });
}
