# jsfx
JSFX

This is the source code to JSFX (originally known as JesuSonic) the real-time programmable FX system. The historical web page for Jesusonic is here: https://www.cockos.com/jsfx/

Development of JSFX began in 2004: it was a text-mode, linux-only, standalone processor application. In the decades since, it has evolved to be module loaded by REAPER, the text-mode UI has gradually been eliminated in favor of modern windowing systems, and many new features have been added.

This source release includes:

- Code to compile jsfx.dll/jsfx.so/jsfx.dylib, via jsfx/Makefile (macOS/Linux) and jsfx.vcxproj (VS2013, can easily be updated for newer VS), which can allow one to modify REAPER's built-in JSFX support.

- Legacy ReaJS VST2: jsfx/reajs-vst2: updated for latest JSFX features; Windows only, requires VST2 SDK.

## Building and installing as a REAPER extension

The modified library can be loaded from REAPER's `UserPlugins` folder, without changing the REAPER application. On macOS and Linux:

```sh
cd jsfx
make              # builds jsfx.dylib or jsfx.so. x86_64 also needs nasm
make install      # builds if needed, and copies it to UserPlugins/reaper_jsfxplus.dylib (or .so)
make uninstall    # deletes it, which restores REAPER's own JSFX
```

- Restart REAPER after installing or uninstalling.
- For a portable install, pass its folder: `make install REAPER_RESOURCE_PATH=/path/to/REAPER`.
- The library is built for the architecture of the current machine, which must match the one REAPER runs as.

On Windows, build `jsfx/jsfx.vcxproj` and copy the resulting DLL to `UserPlugins\reaper_jsfxplus.dll`.

### Enabling and disabling

Use Extensions > JSFX+ > Enabled, or the action "JSFX+: Toggle enabled". The change applies the next time REAPER starts, because effects that are already loaded can't be moved from one library to the other. The setting is saved in `reaper.ini` (`enabled` in `[jsfxplus]`).

When disabled, the extension only registers this menu item and action. It leaves REAPER's own JSFX untouched, and starts no timer or server.

### How it works

REAPER always loads its own JSFX library first, and calls it through the function table that it exports (`JesusonicAPI`). The extension's entry point, `ReaperPluginEntry` in `jsfx/jsfx_api.cpp`, overwrites that table with its own. This relies on undocumented behavior, checked by disassembling REAPER 7.86 for macOS (x86_64), so a REAPER update could break it.

Both libraries stay loaded, so the code editor's control has its own class name (`JSFXPlusCursesWindow`, instead of `WDLCursesWindow`). Keep it when merging WDL. REAPER uses the original name to know that the editor is a text field, and not run global shortcuts while typing: on macOS/Linux the control reports that name once created, on Windows a `hwnd_info` hook does the job.
