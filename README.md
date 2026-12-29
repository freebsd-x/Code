# Code

A code editor for FreeBSD-X: a folder opened as a project, its files in tabs, found by
name and by text, built, run and installed from the window. Text Editor stays the simple
one. MIT, our own code.

- **A project**: Open Folder, or New App (an app of your own name from a starter), or an
  example of the SDK, copied to a folder of yours.
- **Files**: the tree at the side; new, renamed and deleted there; Go to File (Ctrl+P);
  Find in every file.
- **Typing**: brackets and quotes in pairs, the partner of the one at the caret marked,
  indents by the file's own step. Alt+Up and Down move lines, with Shift copy them;
  Ctrl+Shift+K deletes them; Ctrl+/ makes them comments.
  The arrow beside a line folds its block away, as Ctrl+Shift+[ does; Ctrl+Shift+] opens it. Ctrl+D selects the word at the
  caret, and with each press its next place too, Ctrl+Shift+L all of them: what's typed goes
  in each. Esc, or moving the caret, ends that.
- **Git**, when it's installed: what's new, changed or gone since the last commit is marked
  beside the lines; Changes, at the side, lists the files, and commits those that are ticked.
- **Terminal**: a shell of yours in the project's folder, below the text; Ctrl+` goes to it and
  back. It's the Terminal's own view, and ends with the window or the project.
- **Build, Run, Install**: in the panel below, where all of it is seen; a mistake is opened
  at its line by a click. The commands are guessed from the folder (meson, make, cargo, go,
  npm, Python) and can be typed.

What it may do is held to by the desktop, not only by Code: it reads and writes in the one
folder that was picked in the desktop's own chooser, which can be taken back in Settings;
commands start in that folder only, and end with the window. Before the first one in a
folder, a build's or Git's, Code asks whether its authors are trusted.

| File | What it does |
|---|---|
| `src/main.cc` | The window |
| `src/runner.h` | A command run by the desktop, and what it prints |
| `src/files.h`, `src/project.h`, `src/tree.h` | The folder's files: read, saved, listed, searched |
| `src/commands.h`, `src/build_output.h` | What builds it, and a build's mistakes |
| `src/git.h` | What's asked of Git, its answers read, and lines compared |
| `src/examples.h` | Examples and new apps |
| `src/quick_open.h`, `src/edit_ops.h`, `src/cursors.h` | A file by part of its name; editing for code; several cursors |

It's built with the rest of FreeBSD-X (the `build` repository). Its tests: `tests/core_test.cc`,
and the desktop tests `code` and `code-git` in the `scripts` repository.
