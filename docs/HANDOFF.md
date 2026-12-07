# Handoff: what the earlier sessions knew

This is the working knowledge from the chat sessions that built CellNative up to 0.6.41, written
for an agent picking the project up on the owner's PC. `CLAUDE.md` has the rules, the layout and
the USB test loop; `docs/performance.md` has the history version by version. This file is the
rest: who and what, how a build is made, what was tried, and where the open bugs stand.

## The owner and the hardware

- Akeem. PC: Razer Blade 15 (`razerblade15`, 12 threads, 64 GB RAM, Windows user `trill`).
  Phone: Galaxy Z Fold8 (Adreno 840). He tests on the **inner screen**; keep using it so runs
  compare.
- First game: SSX (BLUS30849). The ISO is under `C:\Users\trill\OneDrive\Documents\PS3_GAME`.
  Stay on SSX until it holds 30 fps in an event with sound.
- He wants new installers and phone apps put straight into `C:\Users\trill\Downloads`
  (`CellNative-Setup-X.Y.Z.exe`, `CellNative phone app X.Y.Z.apk`), and the GitHub repo kept
  current. GitHub Releases could not be created from the earlier sessions, so the installer is
  committed under `releases/` (only the latest is kept; update the sha256 in `releases/README.md`
  and the link in `README.md`).
- Explain results in plain language. Say what a build was tested on and what it was not.

## How a release is made

1. ps3recomp is pinned at commit `e85647a`. All CellNative changes to it are one diff,
   `patches/0001-*.patch`. Work in a ps3recomp checkout with the patch applied; regenerate the
   patch with `git diff e85647a..HEAD`. Never `git add -A` there (the tests rewrite
   `scratch/ppu_conformance.cpp`; restore it before committing).
2. Copy the changed files into the bundle's `ps3recomp/` tree and bump `bundle/BUNDLE_ID`
   (`ps3recomp-e85647a+androidNN;sdl-2.32;glslang-15.1.0;<datetime>`) and the same `androidNN`
   in `tools/make_bundle.sh`. The bundle id is how a convert knows the runtime changed.
3. Bump `APP_VERSION` in `cellnative.py`.
4. `python cellnative.py test -o <dir>` builds the self-test pack; copy it to
   `player/selftest.cnpack`; `python cellnative.py phone-app -o <dir>` builds the apk.
5. Installer: `installer/installer.nsi` (set the version), stage `README.md app.ico bundle
   cellnative.py cellnative_gui.py cellnative_iso.py native patches player lsfg` under
   `dist/CellNative/app`, run `makensis`.
6. Commit as `akeem000-ship-it`, push to `main`.

On the PC the faster loop is to skip the installer: edit the installed converter's bundle (or
point `CELLNATIVE_HOME` at a dev copy), convert SSX, `adb push` the pack.

## Tests

- `tools/test_*.py` in ps3recomp. Known failures at the pinned commit, not ours:
  `test_spu_context_registries`, `test_spu_event_producers`; sometimes
  `test_spu_isa_consumer`, `test_pad_file_reports`. File-system tests can fail under load and pass
  alone.
- Vulkan on a PC without the phone: build with `-DPS3RECOMP_BUILD_TESTS=ON
  -DPS3RECOMP_RSX_VULKAN=ON`, run `test_vulkan_engine_paths`, `test_vulkan_backend_smoke`,
  `test_vulkan_direct_present` with the Khronos validation layer on, with `VK_DRAW_BATCH=0` and
  `1` and `VK_ASYNC_PRESENT=0` and `1`; the output files must be byte-identical across modes.
- `tools/spu_raw_modules.py --input EBOOT.elf --out <dir> [--only a,b]` lifts the game's SPU job
  programs. A differential harness (run each lifted function against the interpreter from the
  same random state) found the bugs fixed in 0.6.39-0.6.40; random state makes wild indirect
  branches, so a "different" needs a look before it counts.

## SSX facts worth not rediscovering

- One SPU ELF in the EBOOT (the EA job manager kernel, loaded on six SPU threads; kernel code
  near LS 0x3EF80-0x3FE00) plus 354 raw job modules (5 MB) found by the magic `0x55011055` at
  +0x2C of a 0x30-byte header. Flag `0x80000080`: jobs linked to run at a fixed address; flag
  `0x80000000`: EAAudioCore plug-ins, position independent. Videos are VP6 (`vp6_spu_code`).
- A job returns into the middle of the kernel (not a function start); the dispatcher carries on
  in the interpreter until it meets compiled code again.
- Some modules are relocated when loaded (`humanik_solveheadandneck`: "differs at +0x7D"), so
  their bytes never match the file and they stay interpreted.
- The renderer draws the scene at 1120x584, shadow cascades into a 1280x3072 zeta with no colour
  target, post-processing down to 17x9. An auto-exposure chain (280x146, format 0xB4, "rejected
  colour feedback") is still unsupported.

## Settings that exist (game page > Troubleshooting > Extra settings)

`SPU_MODULES=0` (no compiled job programs), `SPU_MODULES_SKIP=name,name` (prefixes left
interpreted), `SPU_INTERP_UNLIFTED=0`, `VK_ASYNC_PRESENT=0` (wait for the GPU each frame, as
before 0.6.40), `VK_PASS_MERGE=0`, `VK_SNAPSHOT_BATCH=0`, `VK_DEFER_DESTROY=0`,
`VK_DEPTH_AS_COLOR=0`, `RSX_NONE_TARGET=0`, `VK_DRAW_BATCH=0`, `PS3RECOMP_READDIR_NAP=0`,
`VK_SYNC_TRACE=1` (names every wait for the GPU). ps3recomp itself has many more probes
(`grep -rhn 'getenv("P' runtime/ppu`): write watches (`PPU_WWATCH`), call traces
(`PS3_CALLTRACE*`), null-read stacks (`PS3_NULL_READ_STACK`).

## Where things stand (0.6.41)

Working: menus, videos, the start of the tutorial at about 30 fps with sound; 105 of 354 job
programs run compiled; the renderer no longer waits for the GPU at each frame.

### Blocking: the helicopter jump in the tutorial

Symptoms: a freeze (sound continues, no more frames) or a bus error, always at the jump.

What is established, from logs 25, 32 and the `SPU_MODULES=0` run, and from disassembling the
EBOOT:

- `func_00D2B310(mgr)`: takes a recursive mutex (64-bit atomic counter at +0, owner thread at
  +0x10, depth at +8), walks the vector at +0x24..+0x28 of pending items. For each item it reads
  the job handle at item+0x28: `func_00829B2C` (handle has a job pointer) and `func_00829D5C`
  (finished: the top 32 bits of the 64-bit word at the job differ from the generation stored in
  the handle at +8). A finished item is swapped out of the vector, its handle reset
  (`func_00829AE0`), and `func_00D28FAC(item)` destroys it.
- `func_00D28FAC(item)`: `list = *(item+0x34)`; `list[0]` and `list[1]` are two counts, followed
  by two arrays of object pointers. The first array gets a virtual call (slot 1), the second gets
  `func_00728F74` = release: atomic decrement of the refcount at obj+0x18, and at zero a virtual
  call through `obj->vtable[3]`.
- At the jump those pointers are garbage: `0x1336` in log 25, small integers (3, 10) in the
  `SPU_MODULES=0` run (bus error: an atomic on an odd address), a real address whose vtable is
  zero in log 32. Releasing them corrupts the heap; `func_00837234` (the allocator's sorted
  free-list insert) then loops forever on a cyclic list. That is the "Job Thread at 100%".
- It is in 0.6.34 logs too (400 "bctr to NULL" lines at the same place), with every job program
  interpreted, so it is not the compiled job programs and not the 0.6.40 renderer change.

Not established: why the list is garbage. The two candidates are a job reported finished before
it is (the generation word is updated by the SPU job kernel with GETLLAR/PUTLLC and read by the
PPU; ps3recomp has reservation and lock-line code around exactly this), and a job writing its
result (the list) to the wrong place or not at all. A useful first probe: log, in
`func_00D2B310`'s path, the item, its handle (job pointer, generation), the job's 64-bit word and
the first words of `*(item+0x34)` each time an item is destroyed, and watch who writes
`item+0x34`.

### Other open items

- The menu's 3D background: about 20 fps, GPU-bound; 12 draws into 1120x584 take 25 ms (pipe 5)
  and 6 draws 21 ms (pipe 13). Suspects not yet checked: what the translated fragment programs
  cost, and textures sampled without mip levels.
- Frame pacing in gameplay: average 30 fps but p95 near 55 ms.
- An SPU thread stopped once at LS 0x030F8 (0.6.38, after 330 s); not seen since. A branch into
  data now logs the last dispatched addresses and the local store around it.
- Later: the auto-exposure chain, custom music (cellSearch/cellMusic), the unresolved import
  NIDs, a run on the cover screen.
