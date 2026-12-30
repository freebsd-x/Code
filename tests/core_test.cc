#include "../src/build_output.h"
#include "../src/commands.h"
#include "../src/cursors.h"
#include "../src/edit_ops.h"
#include "../src/examples.h"
#include "../src/files.h"
#include "../src/git.h"
#include "../src/libraries.h"
#include "../src/project.h"
#include "../src/quick_open.h"
#include "../src/tree.h"

#include <gtest/gtest.h>

#include <cstdlib>
#include <fstream>
#include <random>

using namespace code;

// ── Opening by name ──

TEST(Cursors, BackspaceTakesWhatTheEditorCallsALetter) {
    const std::string t = "xab xab";
    const auto two = [](std::string_view, size_t at) { return at - 2; };       // (as an emoji of two parts)
    const code::TypedAll a = code::typedAll(t, {{3, 3}, {7, 7}}, U'\b', two);
    EXPECT_EQ(t.substr(0, a.begin) + a.put + t.substr(a.end), "x x");
    EXPECT_EQ(a.spans.at(0).caret, 1u);
    EXPECT_EQ(a.spans.at(1).caret, 3u);
}

TEST(FindIn, AnyLettersCaseAndWholeKoreanWords) {
    using code::Wanted;
    const auto places = [](std::string_view text, Wanted w) {
        std::vector<code::Hit> out;
        code::findIn(text, w, "a", out);
        std::vector<int> at;
        for (const auto& h : out) at.push_back(h.line * 100 + h.column);
        return at;
    };
    EXPECT_EQ(places("x CAF\u00C9\ncaf\u00E9", {"Caf\u00E9"}), (std::vector<int>{103, 201}));
    EXPECT_EQ(places("CAF\u00C9\ncaf\u00E9", {"caf\u00E9", true}), (std::vector<int>{201}));
    EXPECT_EQ(places("\u0414\u0410 \u0434\u0430", {"\u0434\u0430"}).size(), 2u);
    EXPECT_EQ(places("\uAC00\uB098 \uB098", {"\uB098", false, true}), (std::vector<int>{108}));      // (the one by itself)
    std::string line(239, 'a');
    std::vector<code::Hit> out;
    code::findIn(line + "\uAC00\uB098", {"aaa"}, "a", out);
    EXPECT_EQ(out.at(0).text, line);                                                                 // cut between letters
}

TEST(QuickOpen, LettersInOrderAnyCase) {
    EXPECT_GE(fit("xdc", "daemons/xdata/xdata.cc"), 0);
    EXPECT_GE(fit("MAIN", "src/main.cc"), 0);
    EXPECT_LT(fit("zzz", "src/main.cc"), 0);
    EXPECT_LT(fit("niam", "src/main.cc"), 0);            // the order matters
}

TEST(QuickOpen, TheNameCountsMoreThanTheFolders) {
    const std::vector<std::string> paths = {"main/helpers/util.cc", "src/main.cc", "docs/domain.md", "src/remain.h"};
    const auto found = bestFits("main", paths);
    ASSERT_GE(found.size(), 3u);
    EXPECT_EQ(found[0].path, "src/main.cc");
    for (const auto& f : found) EXPECT_NE(f.path, "");
    EXPECT_EQ(bestFits("", paths, 2).size(), 2u);        // nothing typed: the first ones
}

TEST(QuickOpen, WordStartsAndCapitals) {
    EXPECT_GT(fit("ts", "src/terminal_service.cc"), fit("ts", "src/tests.cc") - 40);
    EXPECT_GT(fit("hr", "src/helper_road.cc"), fit("hr", "src/chrome.cc"));
    EXPECT_GT(fit("tm", "TileMap.h"), fit("tm", "atmos.h"));
}

// ── What a build printed ──

TEST(BuildOutput, ClangAndGccLines) {
    const auto p = problemIn("../src/main.cc:12:5: error: use of undeclared identifier 'x'");
    ASSERT_TRUE(p);
    EXPECT_EQ(p->file, "../src/main.cc");
    EXPECT_EQ(p->line, 12);
    EXPECT_EQ(p->column, 5);
    EXPECT_EQ(p->kind, Problem::Kind::Error);
    EXPECT_EQ(p->message, "use of undeclared identifier 'x'");
    const auto w = problemIn("src/a.h:7: warning: unused variable");
    ASSERT_TRUE(w);
    EXPECT_EQ(w->column, 0);
    EXPECT_EQ(w->kind, Problem::Kind::Warning);
    EXPECT_EQ(problemIn("a.cc:3:1: fatal error: 'x.h' file not found")->kind, Problem::Kind::Error);
    EXPECT_EQ(problemIn("a.cc:3:1: note: declared here")->kind, Problem::Kind::Note);
}

TEST(BuildOutput, ColouredAndMesonAndNotAProblem) {
    const auto c = problemIn("\x1b[1m../src/main.cc:3:9: \x1b[0m\x1b[0;1;31merror: \x1b[0m\x1b[1mexpected ';'\x1b[0m\r");
    ASSERT_TRUE(c);
    EXPECT_EQ(c->file, "../src/main.cc");
    EXPECT_EQ(c->message, "expected ';'");
    const auto m = problemIn("meson.build:14:0: ERROR: Unknown variable \"foo\".");
    ASSERT_TRUE(m);
    EXPECT_EQ(m->line, 14);
    EXPECT_FALSE(problemIn("[12/40] Compiling C++ object hello.p/src_main.cc.o"));
    EXPECT_FALSE(problemIn("ninja: build stopped: subcommand failed."));
    EXPECT_FALSE(problemIn("Time: 12:30:15 error: none"));
    EXPECT_FALSE(problemIn(""));
}

TEST(BuildOutput, PlacedInTheProjectAndCounted) {
    EXPECT_EQ(placed("build", "../src/main.cc"), "src/main.cc");
    EXPECT_EQ(placed("build", "gen/x.h"), "build/gen/x.h");
    EXPECT_EQ(placed("build", "../../other/x.cc"), "");  // outside the project
    EXPECT_EQ(placed("build", "/usr/include/stdio.h"), "");
    Count n;
    const auto all = problemsIn("[1/2] x\n../a.cc:1:1: error: e\n../a.cc:1:1: note: n\n../b.cc:2:2: warning: w\nninja: build stopped\n", &n);
    EXPECT_EQ(all.size(), 3u);
    EXPECT_EQ(n.errors, 1);
    EXPECT_EQ(n.warnings, 1);
}

TEST(Output, WhatABuildLacks) {
    const auto lacks = [](std::string_view line) {
        const auto p = problemIn(line);
        const auto m = p ? missingIn(*p) : std::nullopt;
        return m ? (m->header ? "#" : "") + m->name : "";
    };
    EXPECT_EQ(lacks("../src/a.cc:1:10: fatal error: 'box2d/box2d.h' file not found"), "#box2d/box2d.h");
    EXPECT_EQ(lacks("../src/a.cc:1:10: fatal error: fmt/core.h: No such file or directory"), "#fmt/core.h");
    EXPECT_EQ(lacks("meson.build:2:36: ERROR: Dependency \"zlib\" not found (tried pkg-config)"), "zlib");
    EXPECT_EQ(lacks("meson.build:2:36: ERROR: Dependency 'zlib' is required but not found."), "zlib");
    EXPECT_EQ(lacks("../src/a.cc:1:10: warning: 'x.h' file not found"), "");
    EXPECT_EQ(lacks("../src/a.cc:3:1: error: use of undeclared identifier 'x'"), "");
    EXPECT_EQ(lacks("../src/a.cc:3:1: error: '"), "");
    EXPECT_EQ(lacks("../src/a.cc:3:1: error: '' file not found"), "");
    EXPECT_EQ(lacks("meson.build:2:1: ERROR: Dependency \"zlib"), "");
}

TEST(Libraries, TheLikelyNameOfAHeader) {
    for (const auto& [header, name] : std::initializer_list<std::pair<const char*, const char*>>{
             {"box2d/box2d.h", "box2d"}, {"zlib.h", "zlib"}, {"zlib", "zlib"}, {"SDL.h", "sdl2"}, {"SDL2/SDL.h", "sdl2"}, {"SDL3/SDL.h", "sdl3"},
             {"nlohmann/json.hpp", "nlohmann_json"}, {"GL/glew.h", "glew"}, {"entt.hpp", "entt"}, {"png.h", "libpng"}, {"lz4.h", "lz4"},
             {"Eigen/Dense", "eigen"}, {"../own.h", ""}, {"", ""}, {"/a.h", ""}, {"a b.h", ""}, {".h", ""}})
        EXPECT_EQ(lib::likelyName(header), name) << header;
}

// ── Editing ──

TEST(Edit, TheNextLinesIndent) {
    const std::string t = "int main() {\n    if (x) {\n        y();\n";
    EXPECT_EQ(indentAfter(t, 12), "    ");               // after the first {
    EXPECT_EQ(indentAfter(t, 25), "        ");           // after the second
    EXPECT_EQ(indentAfter(t, t.size() - 1), "        "); // after y(); the same again
    EXPECT_EQ(indentAfter("def f():", 8), "    ");
    EXPECT_EQ(indentAfter("\tfoo(", 5, "\t"), "\t\t");
    EXPECT_EQ(indentAfter("x", 99), "");
}

TEST(Edit, ABracketsPartner) {
    const std::string t = "f(a[1], \")\", {b});";
    EXPECT_EQ(partnerOf(t, 1), 16u);                     // ( … ) past the one in the string
    EXPECT_EQ(partnerOf(t, 16), 1u);
    EXPECT_EQ(partnerOf(t, 3), 5u);
    EXPECT_EQ(partnerOf(t, 13), 15u);
    EXPECT_EQ(partnerOf(t, 0), npos);                    // not a bracket
    EXPECT_EQ(partnerOf("((", 0), npos);
    EXPECT_EQ(partnerOf("x", 5), npos);
    EXPECT_EQ(closerOf('{'), '}');
    EXPECT_EQ(closerOf('a'), 0);
}

TEST(Edit, CommentMarks) {
    EXPECT_EQ(commentMark("src/main.cc"), "//");
    EXPECT_EQ(commentMark("tool.py"), "#");
    EXPECT_EQ(commentMark("meson.build"), "#");
    EXPECT_EQ(commentMark("Makefile"), "#");
    EXPECT_EQ(commentMark("notes.txt"), "");
    EXPECT_EQ(commentPair("a.cc").open, "//");
    EXPECT_EQ(commentPair("a.cc").close, "");
    EXPECT_EQ(commentPair("page.css").open, "/*");
    EXPECT_EQ(commentPair("page.html").close, "-->");
}

TEST(Edit, CommentsThatHaveAnEnd) {
    const std::string t = "a {\n    color: red;\n\n    top: 0;\n}\n";
    const auto on = toggleComment(t, 6, 30, "/*", "*/");
    EXPECT_EQ(on.text, "a {\n    /* color: red; */\n\n    /* top: 0; */\n}\n");
    EXPECT_EQ(toggleComment(on.text, on.from, on.to, "/*", "*/").text, t);
    const auto caret = toggleComment("/* x */", 7, 7, "/*", "*/");     // the caret behind it stays behind the text
    EXPECT_EQ(caret.text, "x");
    EXPECT_EQ(caret.from, 1u);
    EXPECT_EQ(toggleComment("/**/", 4, 4, "/*", "*/").text, "");
    EXPECT_EQ(toggleComment("/*/", 0, 0, "/*", "*/").text, "/* /*/ */");
}

TEST(Edit, LinesCommentedAndBack) {
    const std::string t = "int a;\n    int b;\n\n    int c;\nint d;\n";
    const auto on = toggleComment(t, 9, 25, "//");       // from b's line to c's
    EXPECT_EQ(on.text, "int a;\n    // int b;\n\n    // int c;\nint d;\n");
    EXPECT_EQ(on.text.substr(on.from, on.to - on.from), "    // int b;\n\n    // int c;");
    const auto off = toggleComment(on.text, on.from, on.to, "//");
    EXPECT_EQ(off.text, t);
    const auto mixed = toggleComment("a\n// b\n", 0, 5, "//");   // not all commented: all get it
    EXPECT_EQ(mixed.text, "// a\n// // b\n");
    const auto caret = toggleComment("    x = 1", 6, 6, "#");    // a caret alone stays on its letter
    EXPECT_EQ(caret.text, "    # x = 1");
    EXPECT_EQ(caret.from, 8u);
    EXPECT_EQ(caret.to, 8u);
    EXPECT_EQ(toggleComment("x", 0, 0, "").text, "x");
    EXPECT_EQ(toggleComment("\n\n", 0, 1, "//").text, "\n\n");   // only empty lines: nothing
}

TEST(Edit, LinesMovedUpAndDown) {
    const std::string t = "one\ntwo\nthree\n";
    const auto down = moveLines(t, 1, 1, true);
    EXPECT_EQ(down.text, "two\none\nthree\n");
    EXPECT_EQ(down.from, 5u);                            // the caret went with its line
    const auto up = moveLines(down.text, down.from, down.to, false);
    EXPECT_EQ(up.text, t);
    EXPECT_EQ(up.from, 1u);
    EXPECT_EQ(moveLines(t, 0, 0, false).text, t);        // the first can't go up
    const auto two = moveLines(t, 0, 5, true);           // two lines at once
    EXPECT_EQ(two.text, "three\none\ntwo\n");
    EXPECT_EQ(moveLines("a\nb", 2, 2, true).text, "a\nb");       // the last can't go down
}

TEST(Edit, LinesCopiedAndDeleted) {
    const auto down = copyLines("one\ntwo\n", 1, 1, true);
    EXPECT_EQ(down.text, "one\none\ntwo\n");
    EXPECT_EQ(down.from, 5u);
    const auto up = copyLines("one\ntwo", 4, 7, false);
    EXPECT_EQ(up.text, "one\ntwo\ntwo");
    EXPECT_EQ(up.from, 4u);
    EXPECT_EQ(deleteLines("one\ntwo\nthree", 5, 5).text, "one\nthree");
    EXPECT_EQ(deleteLines("one\ntwo\nthree", 5, 5).from, 4u);
    EXPECT_EQ(deleteLines("one\ntwo", 5, 5).text, "one");
    EXPECT_EQ(deleteLines("one\ntwo", 5, 5).from, 0u);
    EXPECT_EQ(deleteLines("one\ntwo\n", 0, 5).text, "");
    EXPECT_EQ(deleteLines("", 0, 0).text, "");
}

// `code` with | where the caret is (and ^ where the selection began), `c` typed; the same after.
std::string type(std::string code, char c, std::string_view step = "    ") {
    size_t anchor = code.find('^');
    if (anchor != npos) code.erase(anchor, 1);
    size_t caret = code.find('|');
    code.erase(caret, 1);
    if (anchor == npos) anchor = caret;
    else if (anchor > caret) --anchor;
    const auto t = typed(code, anchor, caret, c, step);
    if (!t) return "as ever";
    code.replace(t->begin, t->end - t->begin, t->put);
    if (t->anchor != t->caret) code.insert(std::max(t->anchor, t->caret), 1, t->anchor > t->caret ? '^' : '|');
    code.insert(std::min(t->anchor, t->caret), 1, t->anchor < t->caret ? '^' : '|');
    return code;
}

TEST(Edit, ReturnKeepsAndDeepensTheIndent) {
    EXPECT_EQ(type("  a;|", '\n'), "  a;\n  |");
    EXPECT_EQ(type("if x {|", '\n'), "if x {\n    |");
    EXPECT_EQ(type("  f(|)", '\n', "  "), "  f(\n    |\n  )");
    EXPECT_EQ(type("\tif x {|}", '\n', "\t"), "\tif x {\n\t\t|\n\t}");
    EXPECT_EQ(type("def f():|", '\n'), "def f():\n    |");
    EXPECT_EQ(type("  // so:|", '\n'), "  // so:\n  |");
    EXPECT_EQ(type("a ^b|c", '\n'), "a \n|c");
}

TEST(Edit, BracketsAndQuotesInPairs) {
    EXPECT_EQ(type("f|", '('), "f(|)");
    EXPECT_EQ(type("f|x", '('), "as ever");                // before a word: only the one typed
    EXPECT_EQ(type("f(|)", '['), "f([|])");
    EXPECT_EQ(type("f(|)", ')'), "f()|");
    EXPECT_EQ(type("f(g(x|)", ')'), "as ever");            // one is wanting: it goes in
    EXPECT_EQ(type("f(|)", '\b'), "f|");
    EXPECT_EQ(type("f(x|)", '\b'), "as ever");
    EXPECT_EQ(type("a = |", '"'), "a = \"|\"");
    EXPECT_EQ(type("a = \"b|\"", '"'), "a = \"b\"|");
    EXPECT_EQ(type("don|", '\''), "as ever");
    EXPECT_EQ(type("\"\"|", '"'), "as ever");              // the third of \"\"\"
    EXPECT_EQ(type("a ^bc| d", '('), "a (^bc|) d");
    EXPECT_EQ(type("a |bc^ d", '"'), "a \"|bc^\" d");
    EXPECT_EQ(type("a|", 'x'), "as ever");
}

TEST(Edit, IndentTakenBack) {
    EXPECT_EQ(type("  if x {\n      a;\n      |", '}'), "  if x {\n      a;\n  }|");
    EXPECT_EQ(type("        |", '\b'), "    |");
    EXPECT_EQ(type("      |x", '\b'), "    |x");
    EXPECT_EQ(type("a   |", '\b'), "as ever");
    EXPECT_EQ(type("\t\t|", '\b', "\t"), "as ever");
    EXPECT_EQ(type("|", '\b'), "as ever");
}

TEST(Edit, AFilesOwnIndent) {
    EXPECT_EQ(indentStep("a:\n  b:\n    c\n", "x.yml"), "  ");
    EXPECT_EQ(indentStep("/*\n * so\n */\nint f() {\n    x;\n", "x.c"), "    ");
    EXPECT_EQ(indentStep("all:\n\tcc\n", "x"), "\t");
    EXPECT_EQ(indentStep("", "src/main.go"), "\t");
    EXPECT_EQ(indentStep("a\n\n", "main.cc"), "    ");
}

TEST(Edit, TheBracketsAtTheCaret) {
    using P = std::pair<size_t, size_t>;
    EXPECT_EQ(bracketsAt("f(x)", 2), P(1, 3));               // after the first
    EXPECT_EQ(bracketsAt("f(x)", 1), P(1, 3));               // before it
    EXPECT_EQ(bracketsAt("f(x)", 4), P(1, 3));
    EXPECT_EQ(bracketsAt("f(x)", 0), P(npos, npos));
    EXPECT_EQ(bracketsAt("f(x", 2), P(npos, npos));
    EXPECT_EQ(bracketsAt("", 0), P(npos, npos));
}

// ── A project's files ──

struct Folder {
    std::string path;
    int fd = -1;
    Folder() {
        char name[] = "/tmp/code-test-XXXXXX";
        path = ::mkdtemp(name);
        for (const char* d : {"/src", "/build", "/.git", "/docs"}) ::mkdir((path + d).c_str(), 0700);
        put("src/main.cc", "int main() {\n    return answer();  // Answer\n}\n");
        put("src/answer.h", "int answer();\nint answers = 2;\n");
        put("build/main.o", std::string("\0\1\2 answer", 10));
        put(".git/config", "answer");
        put("docs/README.md", "The answer.\n");
        put("meson.build", "project('x')\n");
        fd = ::open(path.c_str(), O_RDONLY | O_DIRECTORY);
    }
    ~Folder() {
        if (fd >= 0) ::close(fd);
        std::system(("rm -rf '" + path + "'").c_str());
    }
    void put(const std::string& file, const std::string& text) const { std::ofstream(path + "/" + file, std::ios::binary) << text; }
};

TEST(Project, ItemsFoldersFirstAndEveryFile) {
    Folder f;
    const auto top = itemsIn(f.fd, "");
    ASSERT_EQ(top.size(), 4u);                           // build, docs, src, meson.build; not .git
    EXPECT_TRUE(top[0].folder);
    EXPECT_EQ(top[0].name, "build");
    EXPECT_EQ(top[3].name, "meson.build");
    std::vector<std::string> files;
    filesIn(f.fd, "", files);
    EXPECT_EQ(files, (std::vector<std::string>{"meson.build", "docs/README.md", "src/answer.h", "src/main.cc"}));   // not build's
    EXPECT_TRUE(itemsIn(f.fd, "nowhere").empty());
}

TEST(Project, FoundInFiles) {
    Folder f;
    const auto any = findInProject(f.fd, {.text = "answer"});
    EXPECT_EQ(any.size(), 5u);                           // README, answer.h twice, main.cc twice; not the object file
    const auto exact = findInProject(f.fd, {.text = "answer", .match_case = true, .whole_word = true});
    ASSERT_EQ(exact.size(), 3u);
    EXPECT_EQ(exact[0].path, "docs/README.md");
    EXPECT_EQ(exact[2].path, "src/main.cc");
    EXPECT_EQ(exact[2].line, 2);
    EXPECT_EQ(exact[2].column, 12);
    EXPECT_EQ(exact[2].text, "    return answer();  // Answer");
    EXPECT_TRUE(findInProject(f.fd, {.text = ""}).empty());
    std::string text;
    EXPECT_FALSE(readText(f.fd, "build/main.o", text));  // not text
    EXPECT_FALSE(readText(f.fd, "../outside", text));
}

TEST(Project, FilesInTheOlderKoreanEncoding) {
    koreantext::prepare();
    char dir[] = "/tmp/code-test.XXXXXX";
    ASSERT_NE(::mkdtemp(dir), nullptr);
    const int top = ::open(dir, O_RDONLY | O_DIRECTORY);
    const std::string was = "// \xB1\xE8\xB9\xCE\xBC\xF6\r\nint \xB0\xA1;\n";     // "김민수", "가"
    ASSERT_TRUE(saveText(top, "old.c", was));
    ASSERT_TRUE(saveText(top, "new.c", "// 김민수\n"));
    ASSERT_TRUE(saveText(top, "west.c", "// Caf\xE9 noir\n"));
    std::string text;
    bool korean = false;
    ASSERT_TRUE(readShown(top, "old.c", text, &korean));
    EXPECT_TRUE(korean);
    EXPECT_EQ(text, "// 김민수\r\nint 가;\n");
    EXPECT_EQ(koreantext::written(text), was);
    EXPECT_FALSE(koreantext::written(text + "🎂"));
    for (const char* other : {"new.c", "west.c"}) {
        std::string raw;
        ASSERT_TRUE(readShown(top, other, text, &korean) && readText(top, other, raw));
        EXPECT_FALSE(korean) << other;
        EXPECT_EQ(text, raw) << other;
    }
    EXPECT_EQ(findInProject(top, {.text = "김민수"}).size(), 2u);
    for (const char* n : {"old.c", "new.c", "west.c"}) EXPECT_TRUE(removeAll(top, n));
    ::close(top);
    ::rmdir(dir);
}

// ── The files: saved, made, renamed, removed ──

namespace {
struct Disk {
    std::string path;
    int top = -1;
    Disk() {
        char t[] = "/tmp/code-test.XXXXXX";
        path = ::mkdtemp(t);
        top = ::open(path.c_str(), O_RDONLY | O_DIRECTORY);
    }
    ~Disk() {
        for (const Item& i : itemsIn(top, "")) (void)removeAll(top, i.name);
        ::close(top);
        ::rmdir(path.c_str());
    }
    void put(const std::string& name, const std::string& text) const { ASSERT_TRUE(saveText(top, name, text)); }
    [[nodiscard]] std::string get(const std::string& name) const { std::string t; return readText(top, name, t) ? t : "(none)"; }
};
}  // namespace

TEST(Files, SavedWholeWithTheModeItHad) {
    const Disk f;
    f.put("run.sh", "one");
    ASSERT_EQ(::fchmodat(f.top, "run.sh", 0755, 0), 0);
    const Stamp before = stampOf(f.top, "run.sh");
    EXPECT_EQ(before, stampOf(f.top, "run.sh"));
    f.put("run.sh", "two, longer");
    EXPECT_EQ(f.get("run.sh"), "two, longer");
    EXPECT_NE(before, stampOf(f.top, "run.sh"));
    struct stat st{};
    ASSERT_EQ(::fstatat(f.top, "run.sh", &st, 0), 0);
    EXPECT_EQ(st.st_mode & 0777, 0755u);
    EXPECT_EQ(itemsIn(f.top, "").size(), 1u) << "something was left beside it";
    EXPECT_FALSE(saveText(f.top, "no/such/folder.txt", "x"));
}

TEST(Files, NewOnesNeverOverOnesThereAre) {
    const Disk f;
    EXPECT_TRUE(makeNew(f.top, "src", true));
    EXPECT_TRUE(makeNew(f.top, "src/a.cc", false));
    EXPECT_FALSE(makeNew(f.top, "src/a.cc", false));
    f.put("src/b.cc", "b");
    EXPECT_FALSE(rename(f.top, "src/a.cc", "src/b.cc"));
    EXPECT_EQ(f.get("src/b.cc"), "b");
    EXPECT_TRUE(rename(f.top, "src/b.cc", "src/c.cc"));
    EXPECT_EQ(f.get("src/c.cc"), "b");
    EXPECT_NE(wrongName("a/b"), "");
    EXPECT_NE(wrongName(".."), "");
    EXPECT_NE(wrongName(""), "");
    EXPECT_EQ(wrongName(".gitignore"), "");
}

TEST(Files, RemovingAFolderFollowsNoLink) {
    const Disk f, other;
    other.put("kept.txt", "kept");
    EXPECT_TRUE(makeNew(f.top, "d", true));
    EXPECT_TRUE(makeNew(f.top, "d/e", true));
    f.put("d/e/x", "x");
    ASSERT_EQ(::symlinkat(other.path.c_str(), f.top, "d/link"), 0);
    EXPECT_TRUE(removeAll(f.top, "d"));
    EXPECT_TRUE(itemsIn(f.top, "").empty());
    EXPECT_EQ(other.get("kept.txt"), "kept");
    EXPECT_FALSE(removeAll(f.top, ""));
}

TEST(Tree, OpenFoldersShowWhatIsInThem) {
    const Disk f;
    (void)makeNew(f.top, "src", true), (void)makeNew(f.top, "src/deep", true);
    f.put("src/deep/x.cc", ""), f.put("a.txt", "");
    Tree t;
    t.read(f.top);
    ASSERT_EQ(t.rows().size(), 2u);
    t.openTo("src/deep/x.cc");
    t.read(f.top);
    ASSERT_EQ(t.rows().size(), 4u);
    EXPECT_EQ(t.rows()[2].path, "src/deep/x.cc");
    EXPECT_EQ(t.rows()[2].depth, 2);
    ASSERT_TRUE(rename(f.top, "src", "source"));
    t.renamed("src", "source");
    t.read(f.top);
    EXPECT_EQ(t.rows().size(), 4u) << "it closed when it was renamed";
    t.toggle("source");
    t.read(f.top);
    EXPECT_EQ(t.rows().size(), 2u);
}

// ── What builds it ──

TEST(Commands, ByTheFilesInTheFolder) {
    const Disk f;
    EXPECT_EQ(commandsFor(f.top), Commands{});
    f.put("main.py", "");
    EXPECT_EQ(commandsFor(f.top).run, "python3 main.py");
    f.put("Makefile", "");
    EXPECT_EQ(commandsFor(f.top).build, "make");
    f.put("meson.build", "project('hello', 'cpp')\n# executable('old', 'x.cc')\nexecutable('hello', 'src/main.cc',\n  dependencies : x)\n");
    const Commands c = commandsFor(f.top);
    EXPECT_NE(c.build.find("ninja -C build"), std::string::npos);
    EXPECT_EQ(c.run, "./build/hello");
    EXPECT_EQ(c.install, "") << "nothing here installs it";
    ASSERT_EQ(::mkdirat(f.top, "Hello.xapp", 0755), 0);
    f.put("bundle.sh", "#!/bin/sh\n");
    ASSERT_EQ(::fchmodat(f.top, "bundle.sh", 0644, 0), 0);
    EXPECT_EQ(commandsFor(f.top).install, "") << "a script that doesn't run";
    ASSERT_EQ(::fchmodat(f.top, "bundle.sh", 0755, 0), 0);
    EXPECT_EQ(commandsFor(f.top).install, "./bundle.sh");
    EXPECT_EQ(programIn("executable('a b; rm', 'x.cc')"), "") << "only a plain name goes into a command";
}

TEST(Commands, TheEndIsSaidAndRead) {
    EXPECT_EQ(wrapped("make"), "make\necho \"[ended $?]\"");
    EXPECT_EQ(wrapped(""), "");
    EXPECT_EQ(wrapped("make", "To'Do"), "cd 'To'\\''Do' || exit\nmake\necho \"[ended $?]\"");
    EXPECT_EQ(wrapped(std::string(200, 'x')), "");
    EXPECT_EQ(endedWith("ninja: done\n[ended 0]\n"), 0);
    EXPECT_EQ(endedWith("x\n[ended 127]\n"), 127);
    EXPECT_EQ(endedWith("killed"), -1);
    EXPECT_EQ(endedWith("[ended "), -1);
}

// ── The examples ──

TEST(Examples, CopiedWholeNeverOverAnother) {
    const Disk sdk, mine;
    (void)makeNew(sdk.top, "examples", true), (void)makeNew(sdk.top, "examples/todo", true), (void)makeNew(sdk.top, "examples/todo/src", true);
    (void)makeNew(sdk.top, "examples/todo/build", true);
    sdk.put("examples/todo/src/main.cc", "int main() {}\n"), sdk.put("examples/todo/build/x.o", "x"), sdk.put("examples/todo/bundle.sh", "#!/bin/sh\n");
    ASSERT_EQ(::fchmodat(sdk.top, "examples/todo/bundle.sh", 0555, 0), 0);
    sdk.put("examples/list.txt", "# a note\nexamples/todo|To Do|A list\n../../etc|Bad|x\n/etc|Bad|x\nbroken\ntemplate-3d|Not there|x\n");
    const auto list = examplesIn(sdk.top);
    ASSERT_EQ(list.size(), 1u);
    EXPECT_EQ(list[0].name, "To Do");
    EXPECT_EQ(list[0].what, "A list");
    EXPECT_EQ(copyExample(sdk.top, list[0], mine.top), "ToDo");
    EXPECT_EQ(mine.get("ToDo/src/main.cc"), "int main() {}\n");
    EXPECT_EQ(mine.get("ToDo/build/x.o"), "(none)");
    struct stat st{};
    ASSERT_EQ(::fstatat(mine.top, "ToDo/bundle.sh", &st, 0), 0);
    EXPECT_EQ(st.st_mode & 0777, 0755u) << "it must run, and be one that can be changed";
    mine.put("ToDo/src/main.cc", "mine");
    EXPECT_EQ(copyExample(sdk.top, list[0], mine.top), "ToDo-2");
    EXPECT_EQ(mine.get("ToDo/src/main.cc"), "mine");
    EXPECT_EQ(copyExample(sdk.top, {"examples/none", "None", ""}, mine.top), "") << "nothing to copy";
    EXPECT_TRUE(examplesIn(-1).empty());
}

TEST(Commands, ATerminalIsTheShellInTheProjectsFolder) {
    EXPECT_EQ(shellIn(""), "");
    EXPECT_EQ(shellIn("Diary"), "cd 'Diary' && TERM=xterm-256color exec \"${SHELL:-/bin/sh}\"");
    EXPECT_EQ(shellIn("it's; ls").substr(0, 16), "cd 'it'\\''s; ls'");
}

TEST(Examples, ANewAppHasItsOwnName) {
    const Disk sdk, mine;
    for (const char* f : {"template", "template/src", "template/Hello.xapp"}) (void)makeNew(sdk.top, f, true);
    sdk.put("template/src/main.cc", "// Hello: an app\nsetTitle(\"Hello\"); say(\"Hello\");\n");
    sdk.put("template/meson.build", "executable('hello', 'src/main.cc')\n"), sdk.put("template/Hello.xapp/manifest.json", "{\"name\": \"Hello\", \"identifier\": \"org.example.hello\"}\n");
    const Example hello{"template", "Hello", ""};
    EXPECT_EQ(copyExample(sdk.top, hello, mine.top, "Diary"), "Diary");
    EXPECT_EQ(mine.get("Diary/src/main.cc"), "// Diary: an app\nsetTitle(\"Diary\"); say(\"Hello\");\n");
    EXPECT_EQ(mine.get("Diary/meson.build"), "executable('diary', 'src/main.cc')\n");
    EXPECT_EQ(mine.get("Diary/Diary.xapp/manifest.json"), "{\"name\": \"Diary\", \"identifier\": \"org.example.diary\"}\n");
    EXPECT_EQ(copyExample(sdk.top, hello, mine.top, "Diary"), "") << "never over one that's there, nor beside it as Diary-2";
    EXPECT_EQ(errno, EEXIST);
    EXPECT_EQ(copyExample(sdk.top, hello, mine.top, "../x"), "");
}

// ── Several cursors ──

namespace {
std::string after(std::string t, std::vector<Span>& at, std::u32string_view typed) {
    for (const char32_t c : typed) {
        const TypedAll a = typedAll(t, at, c);
        t.replace(a.begin, a.end - a.begin, a.put);
        at = a.spans;
    }
    return t;
}
}  // namespace

TEST(Cursors, TheSameWordOneAfterAnother) {
    const std::string t = "int count = recount; count += count1; f(count);";
    EXPECT_EQ(wordAt(t, 6), (Span{4, 9}));
    EXPECT_EQ(wordAt(t, 9), (Span{4, 9})) << "beside it is in it";
    EXPECT_EQ(wordAt("a + b", 2), (Span{2, 2}));
    std::vector<Span> at = {{21, 26}};
    for (auto next = nextSame(t, at, true); next; next = nextSame(t, at, true)) at.push_back(*next);
    EXPECT_EQ(at, (std::vector<Span>{{21, 26}, {40, 45}, {4, 9}})) << "on from the top; not in recount or count1";
    std::vector<Span> any = {{4, 9}};
    while (const auto next = nextSame(t, any, false)) any.push_back(*next);
    EXPECT_EQ(any.size(), 5u);
    EXPECT_FALSE(nextSame(t, {{3, 3}}, false));
    EXPECT_FALSE(nextSame("aaa", {{0, 2}}, false)) << "none lies over another";

    EXPECT_EQ(after(t, at, U"n"), "int n = recount; n += count1; f(n);");
    EXPECT_EQ(after("int n = recount; n += count1; f(n);", at, U"o\b\b총"), "int 총 = recount; 총 += count1; f(총);");
    EXPECT_EQ(at[0].caret, 22u) << "in the order they had, after what was typed";
}

TEST(Cursors, ReturnAndBackspaceAtEach) {
    std::vector<Span> at = {{4, 4}, {9, 9}};
    EXPECT_EQ(after("  a;\n  b;\n", at, U"\nx"), "  a;\n  x\n  b;\n  x\n");
    at = {{0, 0}, {1, 1}, {2, 2}};
    EXPECT_EQ(after("abc", at, U"\b"), "c") << "the first has nothing before it";
    EXPECT_EQ(at, (std::vector<Span>{{0, 0}, {0, 0}, {0, 0}}));
    at = {{3, 0}, {5, 8}};                            // (one selected backwards)
    EXPECT_EQ(after("one, two", at, U"\b"), ", ");
}

// ── Git ──

namespace {
std::string marked(std::string_view was, std::string_view now, int most = 1000) {
    std::string out;
    for (const auto& c : git::changedLines(was, now, most))
        out += "ACR"[static_cast<int>(c.kind)] + std::to_string(c.line) + "+" + std::to_string(c.lines) + " ";
    return out;
}
// As the desktop runs a command there, with none of this person's own Git settings.
std::string ran(const Disk& d, const std::string& command, const std::string& under = "") {
    const std::string whole = wrapped(command, under);
    EXPECT_FALSE(whole.empty()) << "too long for the desktop: " << command;
    std::string out;
    const std::string sh = "cd /dev/fd/" + std::to_string(d.top) + " 2>/dev/null || cd " + git::asWord(d.path) +
                           "\nexport GIT_CONFIG_GLOBAL=/dev/null GIT_CONFIG_NOSYSTEM=1 GIT_CEILING_DIRECTORIES=/tmp GIT_AUTHOR_NAME=T GIT_AUTHOR_EMAIL=t@example.org GIT_COMMITTER_NAME=T GIT_COMMITTER_EMAIL=t@example.org\n" + whole;
    FILE* p = ::popen(("(" + sh + ") 2>&1").c_str(), "r");
    char b[4096];
    for (size_t n; p && (n = std::fread(b, 1, sizeof b, p)) > 0;) out.append(b, n);
    if (p) (void)::pclose(p);
    return out;
}
}  // namespace

TEST(Git, LinesAddedChangedAndRemoved) {
    EXPECT_EQ(marked("a\nb\nc\n", "a\nb\nc\n"), "");
    EXPECT_EQ(marked("a\nb\nc\n", "a\nx\nb\nc\n"), "A1+1 ");
    EXPECT_EQ(marked("a\nb\nc\n", "a\nB\nc\n"), "C1+1 ");
    EXPECT_EQ(marked("a\nb\nc\n", "a\nc\n"), "R1+0 ");
    EXPECT_EQ(marked("a\nb\nc\nd\ne\n", "x\na\nb\nd\nE\n"), "A0+1 R3+0 C4+1 ");
    EXPECT_EQ(marked("", "a\n"), "A0+1 ");
    EXPECT_EQ(marked("a", "b"), "C0+1 ");
    EXPECT_EQ(marked("a\nb\nc\nd", "w\nb\ny\nd", 1), "C0+3 ") << "too much to tell apart: one change";
}

TEST(Git, WhatIsntMarkedIsTheSameInBoth) {
    std::mt19937 any(7);
    for (int round = 0; round < 400; ++round) {
        std::vector<std::string> a(any() % 30), b;
        for (auto& l : a) l = std::string(1, static_cast<char>('a' + any() % 5));
        for (const auto& l : a) {
            if (any() % 5 == 0) b.push_back("new");
            if (any() % 5 != 0) b.push_back(l);
        }
        const auto text = [](const std::vector<std::string>& v) { std::string t; for (const auto& l : v) t += l + "\n"; return t; };
        // The lines of `b` outside the marks must come in `a` in that order, and be as many as a's that stayed.
        std::vector<bool> is(b.size() + 2);
        for (const auto& c : git::changedLines(text(a), text(b)))
            for (uint32_t i = 0; i < c.lines; ++i) { ASSERT_LT(c.line + i, b.size() + 1); is[c.line + i] = true; }
        size_t at = 0;
        for (size_t i = 0; i < b.size(); ++i) {
            if (is[i]) continue;
            while (at < a.size() && a[at] != b[i]) ++at;
            ASSERT_LT(at++, a.size()) << text(a) << "---\n" << text(b);
        }
    }
}

TEST(Git, StatusReadFromWhatItPrints) {
    const auto s = git::statusIn("app/\r\n0123abcd\r\n## main...origin/main [ahead 1]\r\n M app/src/main.cc\r\nD  app/old.h\r\n?? \"app/\\355\\225\\234 \\\"x\\\".txt\"\r\nUU app/both\r\n?? app/.code-m\r\n[ended 0]\r\n");
    ASSERT_TRUE(s);
    EXPECT_EQ(s->branch, "main");
    EXPECT_EQ(s->head, "0123abcd");
    const std::vector<git::Change> want = {{"src/main.cc", 'M', true}, {"old.h", 'D', false}, {"\355\225\234 \"x\".txt", 'A', true}, {"both", 'U', true}};
    EXPECT_EQ(s->changes, want);
    EXPECT_FALSE(git::statusIn("fatal: not a git repository\n[ended 128]\n"));
    EXPECT_FALSE(git::statusIn("")) << "stopped";
    EXPECT_EQ(git::statusIn("\nHEAD\n## No commits yet on trunk\n[ended 0]\n")->branch, "trunk");
    EXPECT_EQ(git::statusIn("\nabc\n## HEAD (no branch)\n[ended 0]\n")->branch, "");
    EXPECT_FALSE(git::shownIn("[ended 128]\n")) << "the last commit hasn't it";
    EXPECT_EQ(git::shownIn("[ended 0]\n"), "") << "it's there, and empty";
    // They fit what the desktop takes, in a new app's folder too (32 letters, and a number after).
    const std::string in(36, 'a');
    EXPECT_FALSE(wrapped(git::statusCommand(), in).empty());
    EXPECT_FALSE(wrapped(git::commitCommand(true), in).empty());
    EXPECT_FALSE(wrapped(git::shownCommand("src/main.cc"), in).empty());
    EXPECT_EQ(git::shownIn("YQo=\r\n[ended 0]\r\n"), "a\n");
}

TEST(Git, ACommitHasTheFilesChosenAndNoOthers) {
    if (std::system("git --version >/dev/null 2>&1") != 0) GTEST_SKIP() << "no Git here";
    const Disk d;
    const std::string in = "it's";                        // the project is a folder of the repository
    (void)makeNew(d.top, in, true);
    const auto put = [&](const std::string& n, const std::string& t) { d.put(in + "/" + n, t); };
    (void)ran(d, "git init -q -b main .");
    const auto status = [&] { const auto s = git::statusIn(ran(d, git::statusCommand(), in)); EXPECT_TRUE(s); return s ? *s : git::Status{}; };
    // As the window does it: the lists written, the command run, the lists gone.
    const auto commit = [&](const std::vector<std::string>& paths, const std::string& message) {
        std::string add, all;
        for (const auto& c : status().changes)
            if (std::find(paths.begin(), paths.end(), c.path) != paths.end()) { all += git::listed(c.path); if (c.to_add) add += git::listed(c.path); }
        put(git::kMessage, message), put(git::kToAdd, add), put(git::kFiles, all);
        const std::string said = ran(d, git::commitCommand(!add.empty()), in);
        for (const char* f : {git::kMessage, git::kToAdd, git::kFiles}) (void)::unlinkat(d.top, (in + "/" + f).c_str(), 0);
        EXPECT_EQ(endedWith(said), 0) << said;
    };
    put("one.txt", "1\r\n\t2\n"), put("*.txt", "star\n"), put("\355\225\234.txt", "k\n"), put("other", "o\n"), put("new\nline", "n\n"), put("\"q\"", "q\n");
    EXPECT_EQ(status().head, "");
    EXPECT_EQ(status().changes.size(), 6u);
    commit({"*.txt"}, "The star\n\nIt's \"whole\" $HOME\n");      // (that name only, not all that fit it)
    EXPECT_EQ(status().changes.size(), 5u);
    EXPECT_NE(ran(d, "git log -1 --format=%B").find("It's \"whole\" $HOME"), std::string::npos);
    commit({"one.txt", "\355\225\234.txt", "new\nline", "\"q\""}, "More\n");
    ASSERT_EQ(status().changes.size(), 1u);
    EXPECT_EQ(status().changes[0].path, "other");
    EXPECT_EQ(status().branch, "main");
    EXPECT_EQ(git::shownIn(ran(d, git::shownCommand("one.txt"), in)), "1\r\n\t2\n");
    EXPECT_FALSE(git::shownIn(ran(d, git::shownCommand("other"), in))) << "the last commit hasn't it";
    // One deleted here, one with Git, one changed; what's left out stays as it is.
    (void)ran(d, "git rm -q " + git::asWord("*.txt"), in);
    ASSERT_EQ(::unlinkat(d.top, (in + "/new\nline").c_str(), 0), 0);
    put("one.txt", "changed\n");
    d.put("above.txt", "not the project's");
    std::string gone;
    for (const auto& c : status().changes) if (c.kind == 'D') gone += c.path + ";";
    EXPECT_NE(gone.find("new\nline;"), std::string::npos) << gone;
    commit({"new\nline", "one.txt"}, "Two\n");
    EXPECT_EQ(git::shownIn(ran(d, git::shownCommand("one.txt"), in)), "changed\n");
    EXPECT_FALSE(git::shownIn(ran(d, git::shownCommand("new\nline"), in)));
    for (const auto& c : status().changes) EXPECT_TRUE(c.path != "one.txt" && c.path != "above.txt") << c.path;
}

// ── Libraries ──

TEST(Libraries, TheListsNamesAndNothingElse) {
    EXPECT_EQ((std::vector<std::string>{"box2d", "nlohmann_json", "libpng"}),
              lib::namesIn("box2d\n  nlohmann_json\nWARNING: old list\nlibpng\n; rm -rf /\n'quoted'\n-o\n../up\n"));
}

TEST(Libraries, TheNewerOnes) {
    using All = std::vector<std::pair<std::string, std::string>>;
    EXPECT_EQ(lib::newerIn("Subproject status\n mine not available in wrapdb.\n fmt not up to date. Have 9.1.0 2, but 12.0.0 1 is available.\n"
                           " box2d up to date. Branch 2.4.1, revision 4.\n zlib not up to date. Have 1.2 1, but 1.3.1 2 is available.\n"),
              (All{{"fmt", "12.0.0-1"}, {"zlib", "1.3.1-2"}}));
    for (const char* bad : {"", " not up to date. Have 1 1, but 2 1 is available.", " a;b not up to date. Have 1 1, but 2 1 is available.",
                            " fmt not up to date. Have 1 1, but  is available.", " fmt not up to date. Have 1 1, but 2;x 1 is available.", ", but fmt not up to date. Have  is available."})
        EXPECT_TRUE(lib::newerIn(bad).empty()) << bad;
    EXPECT_EQ(lib::updateCommand("fmt"), "meson wrap update fmt && meson subprojects download fmt");
    EXPECT_EQ(lib::updateCommand("a b"), "");
}

TEST(Libraries, AWrapSaysItsVersionFolderAndNames) {
    const auto w = lib::readWrap("box2d", "[wrap-file]\ndirectory = box2d-2.4.1\nsource_hash = d6b4\nwrapdb_version = 2.4.1-4\n\n[provide]\nbox2d = box2d_dep\n");
    ASSERT_TRUE(w);
    EXPECT_EQ("2.4.1-4", w->version);
    EXPECT_EQ("box2d-2.4.1", w->folder);
    EXPECT_EQ(std::vector<std::string>{"box2d"}, w->provides);
    const auto g = lib::readWrap("gtest", "[wrap-file]\ndirectory = googletest-1.18.0\n[provide]\ndependency_names = gtest_main, gmock, gtest\nprogram_names = x\n");
    ASSERT_TRUE(g);
    EXPECT_EQ("gtest", g->provides.front());                 // the one with its own name
    EXPECT_EQ(3u, g->provides.size());
    const auto plain = lib::readWrap("foo", "[wrap-file]\nsource_url = https://example.org\n");
    ASSERT_TRUE(plain);
    EXPECT_EQ("foo", plain->folder);
    EXPECT_EQ(std::vector<std::string>{"foo"}, plain->provides);
    EXPECT_FALSE(lib::readWrap("foo", "[wrap-file]\ndirectory = ../../home\n"));
    EXPECT_FALSE(lib::readWrap("foo; rm x", "[wrap-file]\n"));
    EXPECT_FALSE(lib::readWrap("foo", "not a wrap"));
}

TEST(Libraries, LicencesByTheirWords) {
    const auto named = [](std::string_view t) { return lib::licenceOf(t).name; };
    EXPECT_EQ("MIT", named("MIT License\n\nPermission is hereby granted, free of charge, to any\nperson obtaining a copy of this"));
    EXPECT_EQ("zlib", named("3. This notice may not be removed. 2. Altered source versions must be plainly\nmarked as such"));
    EXPECT_EQ("BSD, 3 clauses", named("Redistribution and use in source and binary forms, with ... Neither the name of"));
    EXPECT_EQ("BSD, 2 clauses", named("Redistribution and use in source and binary forms, with or without"));
    EXPECT_EQ("Apache 2.0", named("Apache License\n   Version 2.0, January 2004"));
    EXPECT_FALSE(lib::licenceOf("Apache License\n   Version 2.0, January 2004").shares);
    const auto gpl = lib::licenceOf("GNU GENERAL PUBLIC LICENSE\n  Version 3, 29 June 2007 ... use the GNU Lesser General Public License instead");
    EXPECT_EQ("GPL 3", gpl.name);
    EXPECT_TRUE(gpl.shares);
    const auto lgpl = lib::licenceOf("GNU LESSER GENERAL PUBLIC LICENSE\n Version 2.1, February 1999 ... the ordinary GNU General Public License");
    EXPECT_EQ("LGPL 2.1", lgpl.name);
    EXPECT_TRUE(lgpl.shares);
    EXPECT_TRUE(lib::licenceOf("Mozilla Public License Version 2.0").shares);
    // Two in a file: the one that asks for more is said.
    EXPECT_TRUE(lib::licenceOf("Permission is hereby granted, free of charge, to any person obtaining a copy ... or the GNU General Public License version 2").shares);
    EXPECT_EQ("", named("You may use this if you are nice."));
    EXPECT_TRUE(lib::isLicenceFile("LICENSE") && lib::isLicenceFile("License.txt") && lib::isLicenceFile("COPYING.LIB"));
    EXPECT_FALSE(lib::isLicenceFile("LICENSE.build") || lib::isLicenceFile("README.md"));
}

namespace {
const std::string kBox = lib::asWritten("box2d");
}

TEST(Libraries, AddedToTheStartersMesonBuild) {
    const std::string starter =
        "# executable('other', 'x.cc')\nproject('hello', 'cpp')\n\nexecutable('hello', 'src/main.cc',\n"
        "  dependencies : dependency('fbx-ui', include_type : 'system'))\n";
    const auto one = lib::with(starter, "hello", "box2d");
    ASSERT_TRUE(one);
    EXPECT_EQ("# executable('other', 'x.cc')\nproject('hello', 'cpp')\n\nexecutable('hello', 'src/main.cc',\n"
              "  dependencies : [dependency('fbx-ui', include_type : 'system'), " + kBox + "])\n", *one);
    EXPECT_TRUE(lib::uses(*one, "hello", "box2d"));
    EXPECT_TRUE(lib::uses(*one, "hello", "fbx-ui"));
    EXPECT_FALSE(lib::uses(starter, "hello", "box2d"));
    EXPECT_EQ(one, lib::with(*one, "hello", "box2d"));        // once is enough
    const auto two = lib::with(*one, "hello", "fmt");
    ASSERT_TRUE(two);
    EXPECT_EQ(one, lib::without(*two, "hello", "fmt"));       // and out again, the rest as it was
}

TEST(Libraries, AddedHoweverItsWritten) {
    const auto with = [](std::string_view m) { return lib::with(m, "a", "box2d").value_or("no"); };
    EXPECT_EQ("executable('a', 'a.cc',\n  dependencies : " + kBox + ")", with("executable('a', 'a.cc')"));
    EXPECT_EQ("executable('a',\n    'a.cc',\n    dependencies : " + kBox + ",\n)", with("executable('a',\n    'a.cc',\n)"));
    EXPECT_EQ("executable('a', 'a.cc', dependencies : [" + kBox + "])", with("executable('a', 'a.cc', dependencies : [])"));
    EXPECT_EQ("executable('a', 'a.cc', dependencies : [x, y, " + kBox + "])", with("executable('a', 'a.cc', dependencies : [x, y])"));
    EXPECT_EQ("executable('a', 'a.cc', dependencies : [\n  x,  # ] not the end\n  y, " + kBox + ",\n], install : true)",
              with("executable('a', 'a.cc', dependencies : [\n  x,  # ] not the end\n  y,\n], install : true)"));
    EXPECT_EQ("executable('a', 'a.cc', dependencies : [deps, " + kBox + "])", with("executable('a', 'a.cc', dependencies : deps)"));
    // Another program's is left alone, and so is what's in a string or a comment.
    EXPECT_EQ("executable('b', 'b.cc')\nexecutable('a', 'a.cc',\n  dependencies : " + kBox + ")", with("executable('b', 'b.cc')\nexecutable('a', 'a.cc')"));
    EXPECT_EQ("x = 'executable(\\'a\\', '\nexecutable('a', 'a)b.cc',\n  dependencies : " + kBox + ")", with("x = 'executable(\\'a\\', '\nexecutable('a', 'a)b.cc')"));
    // What can't be done surely isn't done.
    for (const char* m : {"", "executable(name, 'a.cc')", "executable('a', 'a.cc'", "executable('a', 'a.cc', dependencies : [x] + y)",
                          "executable('a', 'a.cc', dependencies : c ? x : y)", "my_executable('a', 'a.cc')", "# executable('a', 'a.cc')"})
        EXPECT_EQ("no", with(m)) << m;
    EXPECT_FALSE(lib::with("executable('a', 'a.cc')", "a", "x'), evil('"));
}

TEST(Libraries, TakenOutAgain) {
    const auto out = [](const std::string& m) { return lib::without(m, "a", "box2d").value_or("no"); };
    EXPECT_EQ("executable('a', dependencies : [x])", out("executable('a', dependencies : [x, " + kBox + "])"));
    EXPECT_EQ("executable('a', dependencies : [x])", out("executable('a', dependencies : [" + kBox + ", x])"));
    EXPECT_EQ("executable('a', dependencies : [x, y])", out("executable('a', dependencies : [x, dependency('box2d'), y])"));
    EXPECT_EQ("executable('a', dependencies : [])", out("executable('a', dependencies : [" + kBox + "])"));
    EXPECT_EQ("executable('a', dependencies : [])", out("executable('a', dependencies : " + kBox + ")"));
    EXPECT_EQ("no", out("executable('a', dependencies : [x,  # why x\n  " + kBox + "])"));       // a note would go too
    EXPECT_EQ("no", out("executable('a', dependencies : [x])"));
    EXPECT_EQ("no", out("executable('a', dependencies : box2d_dep)"));
}

// Whatever is in the file: nothing is read past its end, and what's added is found again.
TEST(Libraries, AnyTextIsSurvived) {
    std::mt19937 rng(20261228);
    const std::vector<std::string> bits = {"executable", "(", ")", "[", "]", "'a'", "'", "'''", ",", ":", "#", "\n", " ", "dependencies", "dependency('box2d')", "x", "\\", "{", "}", "+"};
    int added = 0;
    for (int i = 0; i < 20000; ++i) {
        std::string m = i % 2 ? "executable('a', " : "";
        for (int n = static_cast<int>(rng() % 14); n > 0; --n) m += bits[rng() % bits.size()];
        if (i % 2) m += ")";
        (void)lib::readWrap("a", m);
        (void)lib::without(m, "a", "box2d");
        if (const auto s = lib::with(m, "a", "box2d")) { ++added; EXPECT_TRUE(lib::uses(*s, "a", "box2d")) << m << "\n→ " << *s; }
    }
    EXPECT_GT(added, 100);
}

TEST(Libraries, WhatAProjectHas) {
    char at[] = "/tmp/code-libs.XXXXXX";
    ASSERT_NE(nullptr, ::mkdtemp(at));
    const int top = ::open(at, O_RDONLY | O_DIRECTORY);
    ASSERT_GE(top, 0);
    for (const char* f : {"subprojects", "subprojects/box2d-2.4.1"}) ASSERT_EQ(0, ::mkdirat(top, f, 0755));
    ASSERT_TRUE(code::saveText(top, "subprojects/box2d.wrap", "[wrap-file]\ndirectory = box2d-2.4.1\nwrapdb_version = 2.4.1-4\n\n[provide]\nbox2d = box2d_dep\n"));
    ASSERT_TRUE(code::saveText(top, "subprojects/box2d-2.4.1/LICENSE", "Permission is hereby granted, free of charge, to any person obtaining a copy"));
    ASSERT_TRUE(code::saveText(top, "subprojects/box2d-2.4.1/LICENSE.build", "GNU General Public License"));
    ASSERT_TRUE(code::saveText(top, "subprojects/fmt.wrap", "[wrap-file]\ndirectory = fmt-11\n"));
    const std::string meson = "executable('game', 'main.cc', dependencies : [dependency('box2d')])\n";
    const auto had = code::lib::allHad(top, meson, "game");
    ASSERT_EQ(2u, had.size());
    EXPECT_EQ("box2d", had[0].name);
    EXPECT_EQ("2.4.1-4", had[0].wrap.version);
    EXPECT_EQ("MIT", had[0].licence.name);
    EXPECT_EQ("subprojects/box2d-2.4.1/LICENSE", had[0].licence_file);
    EXPECT_TRUE(had[0].here && had[0].used);
    EXPECT_FALSE(had[1].here || had[1].used);                  // its source isn't fetched
    EXPECT_FALSE(code::lib::readHad(top, "../x", meson, "game"));
    ::close(top);
    ASSERT_EQ(0, std::system(("rm -r " + std::string(at)).c_str()));
}

TEST(Libraries, TheLinesShownBeforeTheyreWritten) {
    const std::string was = "project('a', 'cpp')\nexecutable('a', 'a.cc',\n  install : true)\n";
    const auto now = code::lib::with(was, "a", "fmt");
    ASSERT_TRUE(now);
    const std::string shown = code::lib::changedLines(was, *now);
    EXPECT_NE(std::string::npos, shown.find("dependency('fmt'"));
    EXPECT_EQ(std::string::npos, shown.find("project"));
    EXPECT_EQ("", code::lib::changedLines(was, was));
}
