# EngineLab — guide for agents

**Read `VISION.md` before any task.** This file says *how* to work; `VISION.md`
says *why* and *towards what*. If they conflict, `VISION.md` wins.

This file is deliberately short (ceiling: ~200 lines). To add a rule, remove or
merge another one. The project is English-only: code, comments, UI, docs and
commit messages.

The history to September 2026 (audits, plans, old agent notes; in French) is
in the tag `archive/docs-2026-09`: `git show archive/docs-2026-09:docs/archive/
<file>.md` reads one. A source to consult, not a set of instructions.

## Current priority

The only place where the priority is written: nothing else without the owner's
explicit agreement. Past priorities are in `CHANGELOG.md` and `docs/journal.md`.

**State 2026-12-27**: 0.18.0 prepared, not tagged: the 3-D view (castings, charge
pipes, shadows), the dual clutch's upshift, two launch controls, all accepted by
the owner. No verdict yet on 0.17.0's ECU tuner and gearbox drawings. Held out: the two-stage
intake runner (S28, `claude/hungry-burnell-06ae8e`: its switched curve still
reads under both fixed paths, journal). A release is the owner's call. Old
experiments: `archive/*` tags. Paid sources (never committed): `EngineLab-essais/documents`.

**Next, in order (owner 2026-11-27)**: (1) petrol efficiency, one step at a
time: the RC8's lean BSFC is closed (its spark map and turbine, not the
combustion; journal 2026-12-05, S19), the next step is the owner's; (2) the
exhaust network's single time step (a two-stroke's finer mesh is not real
time; local stepping refuted); (3) the message thread (10-15 ms/s left).
Waiting on the owner: the Hayabusa 4-2-1 report (the owner re-checks), the
two-stroke roadmap's questions (journal 2026-11-25), Blair's six (2026-12-05),
K02/K03 (no data); not asked yet: a lean dyno, gamepad and wheel, settings lot C.

**Standing owner decisions**:
- Every new feature is off by default. No limit on what a user may build;
  an engine that needs a faster PC than the reference one is allowed.
- Refused: macOS, automatic spark calibration, performance timers. A
  two-stroke diesel needs a VISION.md amendment.
- Idles are user-tunable: an idle, and its sound, may be recalibrated
  (2026-11-27). The default-sound rule below still holds at full load.
- Accepted exceptions: 13B power; the flat-6's early-blip dip (0.70 x idle);
  the RD350's slow coast to idle; H1 low-speed hunting; road two-strokes
  11-15 % under their makers at the production mesh (2 % at 25 mm). Audit
  items PH-05, V05-V07 and RT-04 stay as they are (2026-11-17).
- Optimisation bar: bit-exact first; otherwise every dyno row within 0.1 %
  torque and power, `held_rpm_stddev` and every catalogue idle unchanged,
  audio octave bands within 0.1 dB, Geometry `shape` at noise level.
- Knock: the physics stays; `ignition.knock_limit_curve` holds the map under
  the measured limit (the designer measures it at build).
- Closed: Linux (`docs/platforms.md`), editing on the engine. Backfires:
  remade 2026-12-24 at the owner's word (`docs/physical-afterfire.md`). Run a
  full build or `ctest` only when it is really needed.

**Sound leads, unverified**: the ~3.8 kHz ceiling (`docs/physical-afterfire.md`)
and the plane-mode cutoff (`docs/thermoacoustic-architecture.md` 25.2), against
a real recording at a known speed. No fix may require a per-engine recording.

## Working rules

- **Measure before fixing.** This code holds deliberate compensations (flame
  volume fraction × 1.12; an exhaust "voice" layer as a fallback without
  telemetry…). "Fixing" one alone degrades a behaviour that was right: ask what
  compensates downstream.
- **References come from reality** (recordings, literature), never from the
  simulator's current output.
- **One measurement changes one factor.** Changing two proves nothing.
- **Do not change the default sound** unless the task is explicitly a sound
  change, checked with the harness before/after.
- **No new dated document.** A measurement result goes into `docs/journal.md`
  (10 lines maximum per entry, most recent first). What becomes a lasting rule
  goes here, replacing something else.
- **Never "final validation".** Write what was measured and what was not.
- **A refutation is worth an improvement.** `docs/refuted.md` lists what was
  measured and refuted, by domain: **read it before proposing any physics,
  sound or performance change**, and add each new refutation there.

## Build and tests

```
. scripts/vsenv.ps1                                                # EVERY call
cmake --build out/build/windows-vs2022 --config Release            # whole project
ctest  --test-dir out/build/windows-vs2022 -C Release -j 4         # all tests (~27 min)
cmake --build out/build/windows-vs2022 --config Release --target package   # release zip
```

- Linux is never the reference: the `linux-gcc-release` presets build and
  test it, and `ctest` wraps the GUI test in Xvfb itself (no `xvfb-run`).
- Warnings are errors. Green build + green `ctest` is the minimum for any
  change. CI (`.github/workflows/ci.yml`) runs the same steps on every push; a
  `v*` tag publishes a GitHub Release (`release.yml`).
- **`out/build/windows-vs2022` (Visual Studio) is authoritative** for commits
  and every performance figure. `out/build/ninja-release` is only for the fast
  loop; never compare a time between the two trees.
- Ninja: `-j 2` maximum (16 GB for 12 threads → error `C1060` beyond that). Same
  cause for MSBuild: on `C1060`, rerun with `/m:1`. It is not a code bug.
- **Never enable `ENGINELAB_ENABLE_COMPILER_CACHE`**: sccache breaks Ninja's
  header tracking, and a modified header no longer recompiles anything.
- `scripts/vsenv.ps1` pins **BuildTools, MSVC 14.44** (no figure from before
  2026-10-20 is comparable). If CMake picks up VS 18, reconfigure with
  `-DCMAKE_GENERATOR_INSTANCE` at the BuildTools root (and clear `_deps/*`).
- **Stale binary trap**: a wrong target name (`MSB1009`) compiles nothing, and
  `ctest` reruns the old binary (`EngineLabCoreTests`, `EngineLabExhaustTests`,
  `EngineLabPhysicsRegressionTests`...): check the target was relinked.
- A new test must **fail without the fix** (after rebuilding the right target).
- A `ctest` silent after `Start N:` is **stuck**, not slow: judge a binary by
  its CPU delta, never a file's mtime (stdio flushes in 4 KB blocks). A very
  short time can be a failure (`EngineLab.Core` ~54 s alone, aborts in ~8). The
  suite: 131 tests, ~29 min at `-j 4`, throughput-bound (`Core`, user dynos
  `RUN_SERIAL`). **Never run it beside a harness or sweep** (a WSL suite
  included): wall-clock deadlines do not scale by load. A failure seen only
  at `-j 4` is rerun alone before it is believed; an outgrown limit is
  resized from measured times.
- **Release**: bump `project(EngineLab VERSION ...)`, date `[Unreleased]` in
  `CHANGELOG.md`, run `EngineLabEngineFileVersionTests --write-sample
  tests/engine-files`, push the tag `v<version>` (`release.yml` checks they match).

## Instruments

`docs/tests-and-validation.md` (Instruments) describes every tool and its flags.
Three things about them are not in a tool's name.

**Deterministic, so comparable between commits**: `EngineLabAudioRenderHarness`,
`EngineLabGeometrySensitivityHarness`, `EngineLab.CombustionPhasing`,
`EngineLabDriveScenarioHarness`, `EngineLabDynoSweepHarness`,
`EngineLabIntakeDuctBench` (bit-exact: unchanged = physics untouched).
`EngineLabRealtimeBudgetHarness` is not: **only valid interleaved within the
hour**, a control engine the change cannot affect, alternating which variant
runs first, the first run discarded, the minimum of N, `--free-run` (or 1.0 caps).

**Flags whose absence invalidates a run**: `EngineLabAbClipRenderer` needs a
level per segment (one loudness over idle + full load leaves the idle ~23 dB
too quiet); `EngineLabAfterfireHarness` needs `--liftoff-rpm`; `EngineLabPhysicsPerfHarness`
needs `--idle` beside `--trace 1` (`--trace <low rpm>` alone is lugging).

**Flags that separate a real effect from an artefact**: `EngineLabDynoSweepHarness`
`--crank-degrees`, `--coupling-us` and `--frame-hz` resize the mechanical
substep, the exhaust flush clock and the 240 Hz frame; a gas-dynamic feature
stays put when any one changes (sweep mode; `--reference-file` keeps only
`--frame-hz`). `EngineLabGeometrySensitivityHarness`: timbre (`shape`) or level.

## Verified technical traps

- **Silent engine or late commands = physics thread too slow**, not audio.
- **A single short exhaust element sets the time step of the whole network.**
  `ExhaustNetworkLayout::minimumCflLengthM()` gives the real cost of a geometry.
- **`EngineRuntime` weighs ~7.4 MB**: never two on the stack in the same
  function (`0xC00000FD`, shown by ctest as `SegFault`). Use `std::make_unique`.
- **Engine selectors are substrings** (`Twin` matches three).
- **Positional initialisation**: `CylinderState` is filled positionally in
  `EngineSimulator.cpp`: add below the marker, assign by name (`grep` misses it).
- **A high-level setting can be masked per bank or per cylinder**
  (`activeCamshaft()` prefers the bank's camshaft). A "single path" engine reads
  `config.exhaust`, not `path.geometry`.
- **A test's absorber acts once a frame on the frame before's speed**: stiffer
  than half the shaft's inertia a frame (N.m per rad/s) it brakes all or nothing
  (a 25 cc single read 16 bar). `state.torqueNm` once a frame aliases a single's
  firing (80 Hz at 9,600 rpm): average the absorber's torque.
- **An assertion on a quantity forced to zero below a threshold proves nothing**
  until you have checked that the threshold is reached.
- **Misleading fields**: `exhaustPressureKpa` is a peak (back-pressure:
  `exhaustBackPressureKpa`). `residualGasFractionAtSpark` counts combustion
  products only (× ~3.8 for Heywood's); `residualGasFraction` is instantaneous.
  `volumetricEfficiency` is trapped; `deliveredVolumetricEfficiency` is Heywood's.
- **Screen a sweep row with `ve / delivered_ve > 1.05` separately**, with the
  actual limiter/misfire/fault counters (the ratio alone proves no cause). Keep
  the `0.95 × min(redline, limiter)` ceiling; inspect older top-range CSVs.
- **Any average over a window mixing very different levels reflects the loudest
  part** (loudness, event thresholds, cycle averages). Same for a fixed window
  over an unsettled signal: check the drift.
- **The mean hides a hunting engine.** `torque_nm` stays smooth while the
  engine swings 25 % cycle to cycle. `held_rpm_stddev` says the settled engine
  held; brake-torque spread does not (a healthy control reads 26 % at 4.1 rpm).
- **Idles are fragile attractors**: a one-ULP equivalent change can stall an
  engine. Do not revert the optimisation: fix what makes the idle so sensitive.
- **Wrapping phases**: a crank event is a remaining distance, not an absolute
  angle. An accumulator must not receive `forwardPhaseDegrees` without a guard
  (at most 180° per sub-step). A bias added before `fmod` must be whole
  cycles: 1,440 is 360 modulo a rotary's 1,080 (its ports ran 360° off).
- **Conservation is not acoustic passivity.** A flow bias must be a state,
  never a derivative of the flow it drives. Check a closed perturbation and a
  finite plenum; refine mesh, FV time step and reservoir refresh independently.
  A delay line's two ends must share one admittance (the audio cones gained
  power: the ACME single's 6-9 dB radiated excess, journal 2026-11-15).
- **Thread barrier**: count the workers, not the items (an 8 h 52 hang already
  happened). Signature: a single core at 100 %, the others idle.
- **`--exhaust-cell-mm` alone stops at the cell ceilings** (floor 10 mm; 64
  cells a duct, 1,024 a network): `--accuracy` raises them, and its stderr
  line says what ran. A real-time two-stroke is 18-27 % under
  `high-precision`, itself unconverged: a budget limit, not physics. A
  delivery hump read off `max(delivered_ve)` is the lugged through-flow.
- **A four-stroke's idle breathes through the 360 mm cells near the outlet**:
  ambient oxygen reaches the valve (sport 125 trapped/delivered VE 1.8; 1.1
  with `solver.exhaust_outlet_refinement_mm`, opt-in). The idle governor now
  hides it in rpm (1,299 for 1,300); an open-loop carb bike I4 still hunts.

## Document layout

`VISION.md`: the intent; this file: the method (`AGENTS.md` points here).
`docs/*.md`: how each part works, kept up to date with the code (index:
`docs/README.md`). `docs/journal.md`: measurement results, short entries.
`docs/refuted.md`: what not to try again. `CHANGELOG.md`: user-visible
changes per release.
