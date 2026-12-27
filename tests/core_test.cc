#include "../src/build_output.h"
#include "../src/commands.h"
#include "../src/edit_ops.h"
#include "../src/examples.h"
#include "../src/files.h"
#include "../src/project.h"
#include "../src/quick_open.h"
#include "../src/tree.h"

#include <gtest/gtest.h>

#include <cstdlib>
#include <fstream>

using namespace code;

// ── Opening by name ──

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
    sdk.put("examples/list.txt", "# a note\nexamples/todo|To Do|A list\n../../etc|Bad|x\n/etc|Bad|x\nbroken\n");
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
