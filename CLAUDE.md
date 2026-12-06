# CellNative: notes for a coding agent

CellNative converts a PS3 game the user owns into a pack (`.cnpack`) on a Windows PC, and one
Android app (`org.cellnative.app`) runs the packs. It is built on ps3recomp (static recompilation
of the game's PPU and SPU code to C++, plus an HLE runtime and a Vulkan renderer).

## Rules that do not bend

- Game files, keys, decrypted EBOOTs and converted packs never go into this repository, an issue,
  a pull request or any upload. They stay on the user's devices.
- `Lossless.dll` (LSFG) stays on the user's devices too.
- Do not commit keystores or secrets.
- Do not build or run third-party code that was just downloaded without the user's say-so.
- Say what was verified and what was not. A fix that has not run on the phone is "untested".

## Layout

| Path | What |
|---|---|
| `cellnative.py` | the converter (CLI); `cellnative_gui.py` is the window around it |
| `native/` | `android_entry.cpp` (the app's native side), `cellnative.cmake` (how a game is built) |
| `player/` | the Android app (Java) |
| `patches/0001-*.patch` | every change CellNative makes to ps3recomp, as one diff against the pinned commit |
| `tools/make_bundle.sh` | builds the source bundle the installer ships (ps3recomp + SDL + glslang) |
| `installer/installer.nsi` | the Windows installer |
| `docs/performance.md` | what each version changed and what the logs showed; read the last few entries first |
| `docs/HELP-WANTED.md` | open problems |
| `releases/` | the current installer |

The installed converter lives in `%LOCALAPPDATA%\Programs\CellNative` (or where the user put it);
its working files are in `%LOCALAPPDATA%\CellNative`: `work\<TITLE ID>\` holds the lifted C++, the
build tree (`build-android`), `build.log` and the stamps that let a convert skip unchanged steps.
The runtime sources a convert compiles are the bundle's `ps3recomp/` tree; editing a file there and
converting again rebuilds only what changed. The PPU lift (about 30 minutes for SSX) is reused as
long as the lifter itself is untouched.

## The test loop with a phone on USB

`adb` (Android platform tools) must be on PATH and USB debugging on.

```
adb devices                                             # the phone shows as "device"
adb install -r "CellNative phone app X.Y.Z.apk"         # the app
adb push <pack>.cnpack /sdcard/CellNative/              # then add it in the app (Library > Add)
adb shell am force-stop org.cellnative.app
adb pull /sdcard/Android/data/org.cellnative.app/files/logs/BLUS30849.log   # the last run's log
adb pull /sdcard/CellNative/captures/                   # graphics captures (zip per capture)
adb pull /sdcard/CellNative/profiles/BLUS30849.txt      # CPU profile, when profiling is on
adb logcat -d | findstr /i "cellnative libmain DEBUG"   # a native crash the app's own handler missed
```

Per-game switches go in the app: game page > Troubleshooting > Extra settings, one `NAME=value`
per line. The log's first lines list the settings a run used. Somebody still has to play the game
to the point being tested; say exactly where to go and what to look for.

Reading a log: `[RSX FPS]` (frame rate, GPU wait), `[RSX wait]` (which call waited for the GPU),
`[RSX gpu]` (GPU time per pass), `[cpu]` and `[prof]` (threads and hot functions),
`[spu-module]` (job programs running compiled), `[audio-peak]` (0.0000 means silence),
`[crash]` (signal and backtrace). `docs/sending-a-log.md` is the user-facing version.

## State (December 2026, 0.6.41, SSX BLUS30849 on a Galaxy Z Fold8)

- Menus, videos and the tutorial's opening run at about 30 fps with sound.
- Open, blocking: at the tutorial's helicopter jump the game frees a list of objects that holds
  garbage. Depending on the garbage it hangs (a job thread loops in the heap's free-list insert,
  `func_00837234`) or dies with a bus error in `func_00728F74` (an atomic decrement of a refcount
  at a bad address). The caller is `func_00D2B310`: under a mutex it walks a vector of pending
  items and, for each whose job handle reports finished (`func_00829D5C`: the top 32 bits of the
  64-bit word at the job differ from the handle's generation), removes it and destroys its lists
  (`func_00D28FAC`). Either a job is reported finished early or its output is wrong. It happens
  with the compiled SPU job programs on or off (`SPU_MODULES=0`), and the same bad calls are in
  logs from 0.6.34, where the game happened to survive them.
- Open: the menu's 3D background is GPU-bound at about 20 fps (two groups of draws at 21-25 ms).
- See `docs/HANDOFF.md` (what earlier sessions knew, how a release is made, the jump bug in detail)
  and `docs/performance.md` (history) for the rest.
