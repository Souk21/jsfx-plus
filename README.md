# JSFX+

JSFX+ is a mod of REAPER's [JSFX](https://github.com/justinfrankel/jsfx) with a better IDE, and live access to running effects from [JSFX+ for VS Code](https://github.com/Souk21/jsfx-lint/blob/HEAD/editors/vscode/README.md).

The JSFX language is unchanged, so effects stay compatible with REAPER's built-in JSFX.

Reapack link:
```
https://github.com/Souk21/jsfx-plus/raw/main/index.xml
```

## Features

- **Readable help and errors:** scroll or click to see the full text
- **Memory view:** any range of local memory or `gmem`, as numbers or a graph
- **Watchlist:** pin variables and evaluate expressions, e.g. `buf[pos] * 2`
- **Profiler:** average and peak time of each @section
- **REPL:** run code in the live effect
- **Safer recompiling:** preprocessor and `config:` errors no longer reset the sliders
- **Better search:** results while typing, match count, highlighted matches
- **Navigation:** autocomplete, function help and go to definition work across imported files
- **Editing:** macOS text shortcuts, move and delete lines, cursor history
- **Better scrolling:** independent of the cursor, and horizontal with a trackpad or <kbd>Shift</kbd> + mouse wheel
- **Highlighting:** unused variables are dimmed, other occurrences of the word at the cursor are highlighted
- **Better errors:** correct line numbers in imported sections, and warnings no longer hide errors
- **Live reload:** recompile when a file is changed by another program
- **VS Code:** with [the VSCode extension](https://github.com/Souk21/jsfx-lint/blob/HEAD/editors/vscode/README.md), view variables and memory, run code and recompile from the editor

![Watch List](img/watchlist.png)
![Graph View](img/graphview.png)
![Scrollable Help](img/getchar.gif)
![Profiler](img/profiler.png)
![REPL](img/repl.png)

## Install

### ReaPack

In REAPER, go to Extensions > ReaPack > Import repositories, and paste this URL:

   ```
   https://github.com/Souk21/jsfx-plus/raw/main/index.xml
   ```

Go to Extensions > ReaPack > Browse packages, search for `JSFX+`, then right-click it and choose Install. Click OK to apply, then restart REAPER.

### REAPER package

Requires REAPER 7.86 or later.

1. Download `reaper_jsfxplus.ReaperPkg` from the [releases](../../releases) page. It contains all platforms.
2. Drop it on the REAPER window and confirm.
3. Restart REAPER.

### Manual

1. Download the file for your platform from the [releases](../../releases) page.
2. Put it in the `UserPlugins` folder of REAPER's resource path (Options > Show REAPER resource path).
3. Restart REAPER.

If macOS blocks it, run this in the `UserPlugins` folder, then restart REAPER:

```sh
xattr -d com.apple.quarantine reaper_jsfxplus-macos-universal.dylib
```

### Disable or uninstall

To go back to REAPER's own JSFX without uninstalling, uncheck Extensions > JSFX+ > Enabled and restart REAPER.

To uninstall with ReaPack, right-click JSFX+ in Extensions > ReaPack > Browse packages, choose Uninstall, click OK and restart REAPER.

To uninstall a manual install, delete the file from `UserPlugins` and restart REAPER.

## Usage

### Shortcuts

| Action | macOS | Windows / Linux |
| --- | --- | --- |
| Next tab | <kbd>Ctrl</kbd> + <kbd>Tab</kbd> | <kbd>Ctrl</kbd> + <kbd>Tab</kbd> |
| Previous tab | <kbd>Ctrl</kbd> + <kbd>Shift</kbd> + <kbd>Tab</kbd> | <kbd>Ctrl</kbd> + <kbd>Shift</kbd> + <kbd>Tab</kbd> |
| Go to definition | <kbd>Cmd</kbd> + <kbd>Double-click</kbd> | <kbd>Ctrl</kbd> + <kbd>Double-click</kbd> |
| Cursor history, back / forward | <kbd>Cmd</kbd> + <kbd>Opt</kbd> + <kbd>←</kbd> / <kbd>→</kbd> | <kbd>Alt</kbd> + <kbd>←</kbd> / <kbd>→</kbd> |
| Move lines | <kbd>Opt</kbd> + <kbd>↑</kbd> / <kbd>↓</kbd> | <kbd>Alt</kbd> + <kbd>↑</kbd> / <kbd>↓</kbd> |
| Delete lines | <kbd>Cmd</kbd> + <kbd>Shift</kbd> + <kbd>K</kbd> | <kbd>Ctrl</kbd> + <kbd>Shift</kbd> + <kbd>K</kbd> |
| Find: next match | <kbd>Enter</kbd> | <kbd>Enter</kbd> |
| Find: previous match | <kbd>Shift</kbd> + <kbd>Enter</kbd> | <kbd>Shift</kbd> + <kbd>Enter</kbd> |
| Find: toggle match case | <kbd>Cmd</kbd> + <kbd>Opt</kbd> + <kbd>C</kbd> | <kbd>Alt</kbd> + <kbd>C</kbd> |
| Find: toggle whole word | <kbd>Cmd</kbd> + <kbd>Opt</kbd> + <kbd>W</kbd> | <kbd>Alt</kbd> + <kbd>W</kbd> |
| Find: cycle through search modes | <kbd>↑</kbd> / <kbd>↓</kbd> | <kbd>↑</kbd> / <kbd>↓</kbd> |
| Variable filter: add as watch expression | <kbd>Cmd</kbd> + <kbd>Enter</kbd> | <kbd>Ctrl</kbd> + <kbd>Enter</kbd> |
| REPL: previous / next command | <kbd>↑</kbd> / <kbd>↓</kbd> | <kbd>↑</kbd> / <kbd>↓</kbd> |

On macOS, the standard text shortcuts also work: <kbd>Cmd</kbd> or <kbd>Opt</kbd> with arrows, <kbd>Backspace</kbd> and <kbd>Delete</kbd>, and <kbd>Ctrl</kbd> + <kbd>A</kbd> / <kbd>E</kbd> / <kbd>B</kbd> / <kbd>F</kbd> / <kbd>N</kbd> / <kbd>P</kbd> / <kbd>D</kbd> / <kbd>K</kbd>.

### Live reload

> [!NOTE]
> This is not needed if you use JSFX+ for VSCode

To use another editor, check **Live reload** in the side panel of the IDE (off by default). When a file changes on disk, it is reloaded and the effect is recompiled.

- The IDE must stay open, and only files open in its tabs are watched. To watch an imported file, open it in a tab.
- If the file has unsaved edits in the IDE, you are asked before reloading.

## Build

On macOS and Linux (x86_64 also needs `nasm`):

```sh
cd jsfx
make install      # builds, and copies the library to UserPlugins
make uninstall
```

For a portable install, use `make install REAPER_RESOURCE_PATH=/path/to/REAPER`.

On Windows, build `jsfx/jsfx.vcxproj` and copy the DLL to `UserPlugins\reaper_jsfxplus.dll`.

The library must match the architecture REAPER runs as. Restart REAPER after installing or uninstalling.

## Release a new version

Requires [reapack-index](https://github.com/cfillion/reapack-index) 1.2.6 or later (`gem install reapack-index`).

1. Add a `# <version>` section at the top of [CHANGELOG.md](CHANGELOG.md), e.g. `# 1.1`.
2. Copy the version and changes to the ReaPack package, then check it:

   ```sh
   Extension/update.pl
   reapack-index --check --ignore WDL
   ```

3. Commit, then push the commit and a tag:

   ```sh
   git add CHANGELOG.md Extension
   git commit -m "Release 1.1"
   git tag 1.1
   git push origin main 1.1
   ```

   The tag must be identical to the version, without a `v` prefix, because the ReaPack download links use it. Pushing any tag starts a release.

4. Wait for the [release workflow](../../actions/workflows/release.yml) to publish the binaries on the [releases](../../releases) page.
5. Update the ReaPack index and push it. This makes the version available in ReaPack, so don't do it before the binaries are published:

   ```sh
   reapack-index --ignore WDL --commit
   git push origin main
   ```

   The first time, also pass `--name JSFX+` to name the repository.

To test the build on all platforms without releasing, run the release workflow manually from the Actions tab.

## How it works

REAPER loads its own JSFX library first, and calls it through a table of functions. JSFX+ replaces that table with its own when it loads. This is undocumented behavior, so a REAPER update could break it.

## License

[LGPL 2.1](LICENSE), same as JSFX.
