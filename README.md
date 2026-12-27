# Code

A code editor for FreeBSD-X: a folder opened as a project, its files in tabs, found by
name and by text, built and run from the window. Text Editor stays the simple one.
MIT, our own code.

So far, the parts that need no window, each with its tests (`tests/core_test.cc`):

| File | What it does |
|---|---|
| `src/project.h` | What's in the project's folder, every file of it, text found in its files |
| `src/quick_open.h` | A file opened by typing part of its name |
| `src/build_output.h` | A build's output read for its mistakes: file, line, message |
| `src/edit_ops.h` | The next line's indent, a bracket's partner, lines commented and moved |

Not here yet: the window.
