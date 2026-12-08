# The chip, and the three ways it can be asked to stay cool (8 December 2026)

What this phone's hardware actually is, and what Android gives an app to cooperate with its
power and thermal management. Written from the vendor and Android documentation, against the
code in this repository, at the owner's request: "how can they all work together to keep heat
down?"

`docs/heat.md` is the record of what has been measured and tried. This note does not repeat
it. It covers the hardware behind those measurements, and one family of levers that note's
items do not reach: **the app telling the system what it is about to do, so the system can
split the power budget, instead of the governor guessing from history.**

Two of the findings are the kind worth acting on:

1. The app already has an ADPF hint session, and it reports **one total duration**. Reporting
   the CPU and GPU parts separately is what lets Android move the budget between them — and
   the renderer already measures the GPU part.
2. Nothing in this project has ever looked at **GPU memory bandwidth**, which on a tiled GPU
   is usually the largest single power cost. The words "bandwidth", "subpass", "tile memory"
   and "store op" appear nowhere in these notes.

## 1. The hardware

### The SoC

The Galaxy Z Fold 8 runs the **Snapdragon 8 Elite Gen 5 for Galaxy** (SM8850), built on
TSMC's 3 nm N3P process. It is an octa-core chip of third-generation
Oryon cores in a 2+6 configuration, with no efficiency-only cores: all eight are
high-performance cores. The two prime cores run up to 4.74 GHz and
the six performance cores up to 3.63 GHz, though reviews observe
the prime cores at about 4.60 GHz in practice against the 4.74 GHz reference figure.

That matches this project's own measurements exactly: `[heat]` reads cores 0 to 5 topping out
at 3.63 GHz in one clock domain and cores 6 and 7 at 4.74 GHz. **So the six SPU kernels are
running on the six performance cores, and the two prime cores are the pair.**

One consequence worth stating plainly, because it closes a door: **there are no little
cores on this chip.** Work cannot be moved to a low-power cluster, because there isn't one.
Every core is a big core, so the only ways down are fewer cores busy, lower clocks, or less
work. The core-split check in the runtime that handles a 1+3+4 phone has nothing to do here.

Cache is large — 192 KB of L1, 12 MB of L2 and 8 MB of L3, with
24 MB of low-latency cache in total by one account. That is relevant
to the PGO and code-layout items in `docs/cpu-levers.md`: a 1.1 GB `libmain.so` will not sit
in 12 MB, but the hot path could.

Sustained power is the number that matters here and the sources disagree:
one lists a sustained power limit of 8 W, another
a TDP of 5 W. This project measures the phone drawing about 10 W in its first minute.
Either figure puts SSX above what the chip can hold, which is consistent with level 4 arriving
in 10 to 35 seconds whatever the settings.

### The GPU

The Adreno 840 runs at about 1.2 GHz with 18 MB of dedicated
high-speed graphics memory; 1536 shader units across 3
pipelines, and 3 slices, each operating independently.
The 18 MB is "High-Performance Memory" (AHPM), and the GPU supports
Vulkan 1.3. Memory is LPDDR5X at 10.7 Gbps.
Qualcomm claims 20% better power efficiency and 23% more performance for
this GPU than the generation before.

**18 MB of on-chip memory is the most important number in this section**, for the reason in
part 3: on a tiled GPU, what fits on-chip costs almost nothing in power, and what spills to
LPDDR5X costs a great deal.

### The phone around it

The Fold 8 is the first Z Fold with a vapor chamber; the Fold 7 had a
graphite sheet — a 3D vapor chamber curving around the dual-battery
layout, in a body 4.5 mm thick unfolded and 201 g.

A vapor chamber spreads heat; it does not remove it. It raises how much power the phone can
dissipate before the skin sensor reaches a limit, and it makes the skin temperature more even.
It does not change the chip's sustained power budget, and this project's measurements show the
limit being hit anyway. Worth knowing for one practical reason: **the vapor chamber's
behaviour differs folded and unfolded**, because unfolded the heat is spread over twice the
area. Every run so far has been on the inner screen, which is the better case.

Note that the Fold 8's specifications circulated as leaks before launch and the figures above
come from a mix of leak coverage and launch coverage, so treat the body and battery numbers as
approximate. The SoC and GPU figures are Qualcomm's own and agree with what the phone reports.

## 2. The cooperation APIs — where the app and the system can meet

This is the part that answers the question as asked. Android's framework for it is **ADPF**,
the Android Dynamic Performance Framework. Its point is to let an app
provide performance hints so that Android chooses the right CPU clocks and core types
*instead of choosing based on previous workloads*.

That sentence describes this project's problem precisely. run56 found Samsung resetting the
game mode to `battery` at launch, and forcing `performance` took the cores from 28% to 97% of
clock in 20 seconds and the chip to 69 °C. Both of those are the governor reacting to history:
either too slow or too eager. Neither is the app saying what it needs.

### What the app already does

`native/android_entry.cpp` is further along here than the notes suggest. It resolves by
`dlsym` and uses:

- `APerformanceHint_getManager`, `APerformanceHint_createSession`,
  `APerformanceHint_updateTargetWorkDuration`, `APerformanceHint_reportActualWorkDuration`,
  `APerformanceHint_setThreads` (Android 14+), `APerformanceHint_closeSession`,
  `APerformanceHint_setPreferPowerEfficiency` (Android 15+), with a fallback that starts a
  new session on Android 13 where `setThreads` is absent.
- `AThermal_acquireManager`, `AThermal_getCurrentThermalStatus`,
  `AThermal_getThermalHeadroom`, `AThermal_getThermalHeadroomThresholds` (Android 15+),
  which is where `[heat]`'s level and headroom come from.

So the plumbing exists and works. What follows are the gaps, each checked against the code.

### Gap 1: the hint session reports one number, not two

The session calls `APerformanceHint_reportActualWorkDuration(session, actualDurationNanos)` —
a single total. Android 15 added the other form. From Android's own release notes:

> GPU and CPU work durations can both be reported in hint sessions,
> allowing the system to adjust CPU and GPU frequencies together to best meet workload
> demands.

That is the literal answer to "how can they all work together". The call is
`APerformanceHint_reportActualWorkDuration2(session, workDuration)`, where `workDuration` is
an `AWorkDuration` built with `AWorkDuration_create()` and filled by
`AWorkDuration_setActualCpuDurationNanos`, `AWorkDuration_setActualGpuDurationNanos`,
`AWorkDuration_setActualTotalDurationNanos` and
`AWorkDuration_setWorkPeriodStartTimestampNanos`, then released with
`AWorkDuration_release()`. The Java equivalent, `android.os.WorkDuration`, is API 35.

`AWorkDuration` appears nowhere in this repository.

**Why this one is worth doing first of the three:** the renderer already measures the GPU
duration. `PS3RECOMP_VK_GPU_TIME` collects GPU timestamps per pass and `[RSX gpu]` prints
them. The number the system wants is already being computed and thrown away. What has to be
added is the split — CPU time for the frame against GPU time for the frame — and the newer
call. The system then has what it needs to lower the GPU's clock while holding the cores up,
or the reverse, rather than throttling both together as it does now.

Note the documentation's requirement: all timings should be in
`SystemClock.uptimeNanos()` and measured in wall time. The GPU timestamps will need
converting to that clock, not left in the GPU's domain.

### Gap 2: the headroom is read for now, never for later

The code calls `AThermal_getThermalHeadroom(mgr, 0)`. The second argument is
how many seconds into the future to forecast; forecasts further out are
less accurate than nearer ones, and
asking the system to forecast x seconds ahead with the current workload
gives more time to react by reducing the workload before throttling starts.
If `getThermalHeadroom(30)` returns 0.8, then in 30 seconds the headroom is
expected to reach 0.8, which is 0.2 away from severe throttling at 1.0.

With `0`, the app learns it is too hot at the moment it is too hot. This phone reaches level 4
in 10 to 35 seconds, so a forecast of 10 or 15 seconds is the difference between easing off
before the clocks are cut and reacting after. `docs/heat.md`'s item 9 already says to read
the forecast; the code does not. That is a one-argument change plus the decision of what to do
with it.

Two cautions from the documentation: called too frequently the API returns
NaN, specifically if called significantly faster than once per
second. And rather than polling, Android 15 and later offer
`AThermal_registerThermalHeadroomListener` with a callback carrying the current headroom, the
forecast headroom and the forecast seconds, alongside
`AThermal_getThermalHeadroomThresholds` which the app already resolves.

For reference, the seven states `AThermal_getCurrentThermalStatus` returns are
`ATHERMAL_STATUS_NONE` (0), `LIGHT`, `MODERATE`, `SEVERE`, `CRITICAL`, `EMERGENCY` and
`SHUTDOWN` (6). The "level 4" in our logs is `CRITICAL`.

### Gap 3: nothing tells the app which side to cut

Android 16 (API 36) added capacity headroom, separately for each processor:
`getCpuHeadroom` and `getGpuHeadroom`, with `CpuHeadroomParams` and
`GpuHeadroomParams`, in `SystemHealthManager`. The documentation says what they are
for:

> Provides an estimate of available CPU capacity headroom of the device.
> It can also be used with the thermal status and headroom to determine if reducing the CPU
> bound workload can help reduce the device temperature to avoid thermal throttling.

So the division of labour is: thermal status and thermal headroom say **whether** to shed
load; CPU and GPU capacity headroom say **which of the two to shed first**; the hint session
says what the deadline is. Two days of runs have been spent inferring the middle one from
`[cpu]`, `[prof]` and `[RSX gpu]` by hand.

The parameters are built through a builder, with
`CPU_HEADROOM_CALCULATION_TYPE_AVERAGE` or `CPU_HEADROOM_CALCULATION_TYPE_MIN`
over a specified window, and the manager exposes
`getCpuHeadroomMinIntervalMillis()`, `getGpuHeadroomMinIntervalMillis()`
and `getCpuHeadroomCalculationWindowRange()` so the app can ask how often it may poll
and what windows are allowed. These are SDK APIs, so they need JNI from this app's native
entry point, not `dlsym`.

### Gap 4: the app never warns the system before a scene change

The newer hint API has calls for exactly the moment SSX struggles with — walking from a menu
into a 3D course:

- `APerformanceHint_notifyWorkloadIncrease(session, cpu, gpu, identifier)` —
  informs the framework of an upcoming increase in the workload of this
  session.
- `APerformanceHint_notifyWorkloadSpike` and
  `APerformanceHint_notifyWorkloadReset(session, cpu, gpu, identifier)`.

The documentation is explicit about why they exist:
unlike `reportActualWorkDuration`, the "notifyWorkload…" hints are meant to
be sent in advance of large changes in the workload, to keep it from going over the target
when there is a sudden, unforeseen change, and
their effect lasts one cycle, after which `reportActualWorkDuration` catches
up; they should be used judiciously, only where the workload changes substantially.

A course load is a substantial, *predictable* change. The app knows it is happening. Sending
the notice converts a surprise the governor overshoots on into a transition it is ready for.

### Gap 5: the render thread is not declared as the graphics pipeline

The newer API also has a session creation config and a way to tie a session to the surface it
draws into: `ASessionCreationConfig_create`, `ASessionCreationConfig_setGraphicsPipeline`,
`ASessionCreationConfig_setPreferPowerEfficiency`,
`APerformanceHint_createSessionUsingConfig`, and
a call that associates a session with the `ASurfaceControl` or
`ANativeWindow` instances it manages, with
`APerformanceHint_getMaxGraphicsPipelineThreadsCount` giving the per-app
limit of graphics pipeline threads for the device. The feature enum includes
`APERF_HINT_SESSIONS`, `APERF_HINT_POWER_EFFICIENCY`, `APERF_HINT_SURFACE_BINDING`,
`APERF_HINT_GRAPHICS_PIPELINE`, `APERF_HINT_AUTO_CPU` and `APERF_HINT_AUTO_GPU`, probed with
`APerformanceHint_isFeatureSupported`, which checks whether the device
exposes a feature.

The last two names are worth a look on this phone before building anything by hand: a session
that the system drives automatically for CPU and GPU may do better than our own numbers.
`APerformanceHint_isFeatureSupported` answers what this phone offers, in a few lines, with no
run needed. `APerformanceHint_getPreferredUpdateRateNanos` is deprecated in
API 36 in favour of it, so the probe is the supported way to ask.

### A caution about all five

None of these interfaces replaces the system's thermal safety limits
— they are a way to be a better-behaved tenant of a budget, not a way to raise it. The
evidence in `docs/heat.md` is that SSX wants roughly twice the power the phone can sustain, so
these change *how* the shortfall is taken, not whether there is one. What they can plausibly
buy: the throttle arriving later and less abruptly, the cut landing on the side that costs the
player least, and an end to the pattern where the governor runs the clocks to 97% and then the
phone takes them away.

For a sense of scale from others: Arm's Unreal demo measured about 57%
better frame rates with ADPF enabled and kept the device within 1.0 thermal headroom,
and NCSoft's Lineage W held a stable 60 fps with thermal headroom below
1.0. Both are ordinary games within budget rather than a recompiled PS3 title at twice
budget, so do not expect those numbers here.

## 3. The GPU side nobody has looked at: bandwidth

This is the second finding, and it is independent of everything above.

The Adreno 840 is a **tile-based** GPU. It renders the screen in small regions in on-chip
memory — the 18 MB of AHPM — and writes results out to LPDDR5X. The consequence:

> For a Vulkan developer, this architecture means that memory bandwidth is
> often the most significant performance factor. If you can keep your data within the tile
> memory, your application will be faster and consume less power.

And on getting it wrong:

> On tiled architectures, using redundant load or store operations leads to
> wasted bandwidth which reduces performance and increases power consumption.

**None of this has been examined in this project.** `docs/performance.md` notes in passing that
a render pass costs "a load and a store of the whole target on a tile-based GPU", and
`VK_PASS_MERGE` merges consecutive batched draws into one pass. Beyond that, the words
bandwidth, subpass, tile memory, GMEM, `DONT_CARE`, load op and store op appear nowhere in
these notes. Every heat experiment so far has been about clocks, cores, SPU scheduling and
resolution.

The reason to care is that there is a measured number for it. Samsung and Khronos compared the
same frame drawn with subpasses against separate render passes:

> Subpasses: 49 fps (31-56), 725 mA. Separate Render Passes: 41 fps (25-45),
> 872 mA.

That is about **17% less current for the same picture**, from pass structure alone. Against a
10 W draw and a 5 to 8 W budget, a saving of that order is not decisive but it is the same size
as everything else on the table, and unlike the CPU items it does not touch the hand-off at
all.

What to look at, in the order a tiler rewards:

1. **Count the passes a frame.** `[RSX gpu]` already prints one line a pass with its size and
   draw count, so the number can be read off a log that already exists, with no new code. On a
   tiler each extra pass is a framebuffer round trip to and from system
   memory, because `STORE_OP_STORE` writes to system memory and `LOAD_OP_LOAD` reads from
   it.
2. **Audit the load and store ops.** The rule is
   clear or invalidate each attachment at the start of a render pass with
   `LOAD_OP_CLEAR` or `LOAD_OP_DONT_CARE`, and
   keep depth and stencil transient: if they are not needed after the pass,
   mark them `LOAD_OP_CLEAR` and `STORE_OP_DONT_CARE`. A depth buffer stored when
   nothing reads it is a full-size write to LPDDR5X every frame for nothing. This project's
   renderer has a depth-as-color path and writes depth copies, so it is worth checking what is
   actually stored.
3. **Prefer subpasses to separate passes.** Subpasses keep the data on-chip
   and read from GMEM instead of system memory; the measured current above is the
   payoff.
4. **The upscale pass.** `docs/heat.md` item 8 records that the game draws at 1280x720 and the
   final pass stretches to 2448x1848. That last pass reads and writes at the panel's full
   size every frame — the single largest piece of bandwidth in the frame, and it exists only
   to scale. Item 8's own suggestion, a swapchain at the game's size with the display doing
   the stretch, removes the traffic rather than reducing it. This note is a second reason to
   do it: not fewer pixels shaded, but fewer bytes moved.
5. **Reduced precision.** Use reduced precision to improve performance and
   reduce power consumption. Lifted PS3 shaders are unlikely to need fp32 throughout.
6. **Qualcomm's own extension.** `VK_QCOM_tile_memory_heap` allows
   allocating in GMEM and specifying when allocations persist across render passes —
   Adreno-specific and worth checking for on this driver, since 18 MB is a large tile budget
   to leave unused.

One hazard to know about before tuning pass structure:
if the bins are too complex, newer Adrenos will switch from tile to
immediate rendering. Immediate mode means the bandwidth saving disappears, so a change
that looks like fewer passes can cost more if it makes a bin too heavy. Measure, don't assume.

## 4. So how do they work together?

Put plainly, there are three agents and they currently do not talk:

- **The game** knows what it is about to do — load a course, start a replay, sit in a menu —
  and knows what it costs, because the renderer times the GPU and the profiler times the CPU.
- **Android** controls the clocks and the thermal budget, and currently guesses the game's
  needs from the recent past, which is why the clocks go to 97% and then get taken away.
- **The hardware** has one power budget shared by eight big cores, a GPU and the memory
  controller, and no low-power cluster to retreat to.

The cooperation, in the order it should be built:

1. **Tell the truth about the split.** Report CPU and GPU durations separately
   (`AWorkDuration` + `reportActualWorkDuration2`). The system can then move the budget to
   whichever side is actually short. The GPU number already exists.
2. **Look ahead instead of behind.** Pass a forecast to `AThermal_getThermalHeadroom`, or
   register the headroom listener, and act at a threshold below 1.0 rather than after the
   clocks drop. `docs/heat.md` item 9 has the plan; the code passes 0.
3. **Ask which side to give up.** `getCpuHeadroom` and `getGpuHeadroom` turn "we are too hot"
   into "the GPU has room, cut the CPU work" or the reverse, replacing the manual log reading
   of the last two days.
4. **Warn before the jump.** `notifyWorkloadIncrease` before a course load, so the governor
   is not surprised by something the game knew was coming.
5. **Move fewer bytes.** The bandwidth work in part 3, which lowers the GPU's share of the
   budget without the game drawing anything differently, and so leaves more of the budget for
   the six SPU kernels that are the real problem.
6. **Probe first.** `APerformanceHint_isFeatureSupported` says what this phone supports,
   including `APERF_HINT_AUTO_CPU` and `APERF_HINT_AUTO_GPU`, which might do items 1 and 3
   automatically. A few lines, no run needed, and it should come before any of the above.

Item 6 costs almost nothing and may change the plan, so it goes first in practice. Item 1 is
the one with a measured input already in hand. Item 5 is the only one on this list that does
not depend on a run to evaluate, because the pass count can be read from logs already taken.

## What this does not claim

- None of it raises the power budget. SSX wants about twice what the chip sustains; these
  change how the shortfall is distributed and when it bites.
- The Fold 8 body and battery figures come from leak and launch coverage, not a teardown.
- The 17% current figure is Samsung and Khronos measuring their own scene, not ours.
- Whether this phone's driver and firmware honour the CPU-and-GPU split, the workload notices
  and the auto features is a question `APerformanceHint_isFeatureSupported` answers and this
  note does not.

## Sources

Hardware:
- Qualcomm Snapdragon 8 Elite Gen 5 announcement coverage — core configuration, N3P, Adreno 840 efficiency claims: https://gadgets.beebom.com/news/qualcomm-snapdragon-8-elite-gen-5-announced
- Clocks, cache, sustained power limit, GPU pipelines and shader counts: https://nanoreview.net/en/soc/qualcomm-snapdragon-8-elite-2
- AHPM, observed prime clock, LPDDR5X rate, Vulkan 1.3: https://loadsyn.com/snapdragon-elite-gen-5-gaming-test-throttling-solved/
- Adreno 840 clock and 18 MB graphics memory: https://baike.baidu.com/en/item/Snapdragon%208%20Elite%20Gen%205/1437734
- Slices and all-big-core configuration: https://cyberraiden.wordpress.com/2026/02/18/deep-dive-snapdragon-8-elite-gen-5-full-specifications-architecture-and-innovations-explained/
- Fold 8 vapor chamber as a first for the Z Fold line: https://thezfoldcase.com/blogs/news/samsung-galaxy-z-fold-8-vs-z-fold-7-every-spec-every-leak-every-difference-explained
- Fold 8 3D vapor chamber, thickness and weight: https://sundayguardianlive.com/tech-news/samsung-galaxy-z-fold-8-galaxy-foldable-phone-launched-check-specifications-features-pricing-expected-availability-date-all-you-need-to-know-243820/

ADPF:
- Android 15 feature list — CPU and GPU work durations reported together, power-efficiency mode, headroom thresholds: https://developer.android.com/about/versions/15/features
- NDK Performance Hint Manager reference — every APerformanceHint and AWorkDuration name used above: https://developer.android.com/ndk/reference/group/a-performance-hint
- NDK Thermal reference — AThermal names, the seven statuses, the NaN rate limit: https://developer.android.com/ndk/reference/group/thermal
- Thermal API guide — the forecast argument and the getThermalHeadroom(30) example: https://developer.android.com/games/optimize/adpf/thermal
- android.os.WorkDuration — API 35, uptimeNanos requirement: https://developer.android.com/reference/android/os/WorkDuration
- Android 16 release notes — getCpuHeadroom and getGpuHeadroom: https://android-developers.googleblog.com/2025/06/android-16-is-here.html
- SystemHealthManager reference — the headroom methods and polling-interval queries: https://developer.android.com/reference/android/os/health/SystemHealthManager
- CpuHeadroomParams reference — calculation types: https://developer.android.com/reference/android/os/CpuHeadroomParams
- getCpuHeadroom's own wording on using it with thermal status to decide whether to cut CPU work: https://learn.microsoft.com/en-us/dotnet/api/android.os.health.systemhealthmanager.getcpuheadroom
- Why hints exist at all — Android choosing clocks from previous workloads: https://joaomagfreitas.link/reads/optimize-thermal-and-cpu-performance-with-the-android-dynamic-performance-framework/
- How to combine thermal status, headroom, capacity headroom and a hint session; none of them replaces the system's thermal limits: https://github.com/Gracker/android-internals-wiki/blob/master/src/part5-app/ch25-power-size/09-thermal-throttling-performance.md
- Arm's Unreal ADPF demo, 57% frame-rate figure: https://developer.android.com/stories/games/arm-adpf
- NCSoft Lineage W, 60 fps under 1.0 headroom: https://developer.android.com/stories/games/lineagew-adpf

Tile-based rendering and bandwidth:
- Vulkan Documentation Project, TBR best practices — bandwidth as the dominant factor, load and store ops as the tool: https://docs.vulkan.org/guide/latest/tile_based_rendering_best_practices.html
- Khronos forum summary — transient depth and stencil, LOAD_OP_CLEAR with STORE_OP_DONT_CARE: https://community.khronos.org/t/tile-based-rendering-best-practices/112538
- Writing an efficient Vulkan renderer — redundant load/store wastes bandwidth and power: https://zeux.io/2020/02/27/writing-an-efficient-vulkan-renderer/
- Vulkanised 2023, Samsung and Khronos — the 725 mA against 872 mA measurement, subpasses over separate passes, reduced precision: https://vulkan.org/user/pages/09.events/vulkanised-2023/vulkanised_2023_battle_tested_optimisations_for_mobile_v2.pdf
- Vulkanised 2026 — GMEM round trips, VK_QCOM_tile_memory_heap, Adreno falling back to immediate mode on complex bins: https://vulkan.org/user/pages/09.events/vulkanised-2026/1415-Lucas-Silva-DevshGraphicsProgramming.pptx.pdf
- Android Developers, efficient render passes on tile-based hardware: https://medium.com/androiddevelopers/efficient-render-passes-on-tile-based-rendering-hardware-621070158e40
- Vulkan Samples, render pass attachment best practices: https://gpuopen-librariesandsdks.github.io/Vulkan-Samples/samples/performance/render_passes/

---

## Added 8 December, 14:30: an answer to the load/store audit

`CLAUDE.md` on `heat-and-sound-work` (commit 8f0a4a2, 13:26) read this note against the
renderer and run46 and came back with a result that is half a confirmation and half a
correction. Taking the correction first, because it stands:

> It is not where the GPU time goes: the two heavy passes take 14 to 19 ms each for 4 to 12
> draws into 1120x584, while loading and storing that colour and depth (about 5 MB) is roughly
> 0.1 ms of memory traffic. The scale at 75% (56% of the pixels) took the GPU time from 42 to
> 46 ms to 25 to 30: the cost follows the pixels.

That is right and it settles the attachment-hygiene question: every pass loading and storing
every attachment is wrong, but fixing it buys about 0.1 ms, not the 17% from the Samsung and
Khronos measurement quoted above. **Take that figure as not applying here.** It came from a
scene with many passes; two heavy passes a frame is a different shape of problem.

The audit then named two candidates it could not separate without a GPU profile: the driver
rendering those passes straight to memory instead of in tile memory, and the pixel programs
of pipes 5, 13 and 79 being expensive per pixel at fp32. Both scale with pixel count, which
is why the 75% scale run cannot tell them apart.

### The first candidate has evidence, and it is the draw count

Adreno chooses per pass. Mesa's own description of the hardware: Adreno is mostly a tile-mode
renderer, with the option to bypass tiling ("gmem") and render directly to system memory
("sysmem"). Qualcomm calls the chooser FlexRender, and its mobile best-practices page says the
heuristics are not exposed to developers but names the scenarios that generally trigger direct
mode. Two of them, quoted:

> - High ratio of texture samples in vertex shaders to vertices
> - Small number of vertices and/or draw calls

**The heavy passes are 4 to 12 draws.** That is a small number of draw calls by any reading,
and it is the audit's own figure. So the likeliest explanation for "the cost follows the
pixels" is not that the pixel programs are expensive — it is that those passes are being
rendered in direct mode, where there is no tile memory in front of the attachments and every
depth test, blend and colour write is a system-memory access at full resolution.

If that is what is happening, three things follow that are worth more than the attachment
cleanup:

1. The direction of the fix is the opposite of the intuition. The problem would be too *few*
   draws in the pass, not too many. Anything that puts more work into one pass — more
   aggressive `VK_PASS_MERGE`, subpasses instead of separate passes — pushes FlexRender
   toward GMEM rather than away from it.
2. The attachment load and store ops stop being a rounding error, because in direct mode they
   are not the only traffic: the whole pass is traffic.
3. It explains why the GPU limit falling to 222 MHz hurts so much more than a clock cut should
   (`docs/heat.md`: passes taking about 80 ms against half that in the run before). A pass
   bound by memory accesses at a throttled clock loses twice.

Note the list above is partial. Qualcomm's page is rendered by JavaScript and could not be
read in full from here, so there may be further triggers; the two quoted came through a search
result for that page. Worth reading in a browser before acting on it.

### A test that separates the two without a profiler

The audit is right that Snapdragon Profiler or the driver's counters would settle it. There is
also a desk test that needs neither, and it works because the two candidates differ in what
they are sensitive to:

**Replace the pixel program of the heavy pass with a trivial one — write a constant colour —
leaving the draw count, the geometry, the pixel count, the overdraw and the attachments
exactly as they are.**

- If the GPU time barely moves, the pixels are not being shaded expensively. The time is in
  the attachment accesses, which means direct mode, which means candidate one.
- If the time collapses, the pixel programs are the cost and candidate two is the answer; then
  reduced precision and shader work are the lever, and the pass structure is a side issue.

This project already compiles guest pixel programs, so forcing one to a constant is a change
in the compiler path rather than new infrastructure, and it is a throwaway diagnostic build,
not something to keep. The picture will be wrong, which is the point: it is a measurement, not
a frame.

A second, cheaper variant if the above is awkward: run the same scene with depth testing and
blending disabled on those passes. Both are per-access work in direct mode and nearly free in
tile memory, so the same logic applies, with the same caveat that the picture is wrong.

### Two corrections to this note, found while checking the above

- **The 18 MB figure above should not be read as the tile budget.** It comes from Qualcomm's
  and the press's description of the Adreno 840's dedicated high-speed memory. Mesa's hardware
  documentation describes Adreno's GMEM — the memory that actually holds attachments during
  tiled rendering — as roughly 128 KB to 1 MB depending on the part, on the generations it
  documents. Whether the 840's 18 MB is usable as GMEM, or is a cache behind it, is not
  established here. It does not change whether tiling happens, only how many tiles a target
  is split into, but the sentence calling it "the most important number in this section"
  claimed more than is known.
- Two further things Qualcomm's page says that bear on passes this project already has:
  for depth-only rendering such as a depth prepass, use an empty fragment shader and disable
  framebuffer writes to use Fast-Z; and invalidate framebuffer contents as early as possible
  so the driver does not wastefully resolve GMEM to system memory. The renderer's depth-only
  path and its `VK_IMAGE_LAYOUT_GENERAL` on every attachment are both worth a look against
  those, independent of everything above.

### What I would do with this

The pixel-program test first, because it decides which of the two bodies of work is worth
doing and it needs one diagnostic build and one run, with no profiler and no new tooling. If
it points at direct mode, the pass structure work has a measured reason behind it and the
attachment ops come along for free. If it points at the shaders, say so and this section was
a wrong turn — the audit's second candidate was right and fp32 is the thing to attack.

Either way the 17% figure quoted earlier in this note is withdrawn as inapplicable, on the
audit's evidence.

### Running that test twice without a person at the phone

`docs/unattended-runs.md` is the spec for it: pad input recorded once by hand and replayed
through `ps3recomp_touch_pad_set`, so A and B get byte-identical input, with the app stopping
itself on a time limit and on a heat limit rather than depending on the harness. The owner's
constraint is that the stopping lives in the app, and the first runs happen with him watching.
