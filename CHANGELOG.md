# 1.0.2

- Add .ReaperPkg

# 1.0.1

## Fixed

- Wrong background color in the left margin of expanded function help

# 1.0

Initial release.

## Added

**Side panel**
- Memory view for local memory and `gmem`, with optional hex or graph
- Variables can be pinned to the top of the watch list
- Watch expressions, added from the variable filter field
- Profiler: average, peak and share of the real-time budget per section
- REPL
- Live reload option: reloads and recompiles when a file is changed by another program

**Navigation**
- Go to definition works on variables
- Autocomplete, function help, go to definition and the function list include imported files

**Search**
- Search while typing, with match count and all visible matches highlighted
- Search prompt stays open when going to the next / previous match
- Shortcuts to toggle match case and whole word
- Replace shows the number of matches before replacing

**Editing**
- Shortcuts to move lines, delete lines and switch tabs
- Shortcuts to go back / forward through cursor positions
- macOS text shortcuts (Cmd / Option / Ctrl)

**Display**
- Variables that are only read or only written are dimmed
- Other occurrences of the selection or the word at the cursor are highlighted
- Horizontal scrolling with a trackpad, horizontal wheel or Shift + mouse wheel

**Integration**
- Loads as a REAPER extension, with a menu item to disable it (Extensions > JSFX+ > Enabled)
- Local server used by the [VS Code extension](https://github.com/Souk21/jsfx-lint/blob/HEAD/editors/vscode/README.md) to read variables and memory, run code and recompile

## Changed

- Long function help, paths and messages can be scrolled, or clicked to expand
- Scrolling no longer moves the view back to the cursor
- Function help no longer covers the tabs
- Messages stay visible until the next key or click
- Compile errors are cut at 1024 characters instead of 256
- Autocomplete adds the closing parenthesis for functions without parameters
- Go to definition puts the cursor on the name instead of selecting the line
- Added a left margin in the code editor
- Side panel controls wrap and list columns stretch to fit the panel width
- Refresh button and checkboxes moved to the top of the side panel
- "Open in external editor" button renamed to "External"
- Added tooltips and placeholder text in the side panel (macOS / Windows)

## Removed

- `@spl%` and `@splAvg` in the variable list, replaced by the profiler

## Fixed

- Preprocessor and `config:` errors removed all sliders and lost their values
- Warnings could hide compile errors
- Wrong line numbers for errors in imported sections when using `<? ?>`
- Replace All could hang in token mode
- Variable filter was not applied while typing with auto-refresh off
- Small trackpad movements were lost when scrolling slowly
