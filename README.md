# EngineLab

[![CI](https://github.com/zolaski333/EngineLab/actions/workflows/ci.yml/badge.svg)](https://github.com/zolaski333/EngineLab/actions/workflows/ci.yml)
[![Release](https://img.shields.io/github/v/release/zolaski333/EngineLab?include_prereleases&sort=semver)](https://github.com/zolaski333/EngineLab/releases)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE.md)
![Platform: Windows x64 | Linux x64](https://img.shields.io/badge/platform-Windows%20x64%20%7C%20Linux%20x64-lightgrey)

**Build any engine. Hear it run. The sound is computed from the gas in its
pipes, not played from samples.**

![EngineLab: an LS3-like crossplane V8 on the dyno near its redline, with its torque and power curves over a turbo six's](docs/media/main-window.jpg)

EngineLab simulates an engine cycle by cycle — air in, combustion, exhaust
out — and what you hear is the pressure it computes at the valves, carried
down the pipes to the tailpipe. Lengthen a header, change the firing order or
fit a turbo, and the sound, the torque curve and the 3-D view all follow.

- **Design** almost anything: a single, a V8, a W16, a radial, a two-stroke, a
  rotary, a diesel, up to 32 cylinders.
- **Tune** it while it runs: spark, fuel, boost, cams, exhaust, gearbox.
- **Measure** it on the dyno and **drive** it through the gears.
- **Take the sound with you**: WAV files, or a loop pack for games.

Free, open source (MIT), for Windows and Linux.
**[Download the latest version](https://github.com/zolaski333/EngineLab/releases)**
· [User guide](docs/user-guide.md) · [What's new](CHANGELOG.md)

> **Project status: early.** The physics, tooling and real-time pipeline are
> solid and heavily tested. The sound is not there yet: in blind listening
> against real recordings, engines are recognisable by their cylinder count and
> firing rhythm, but not yet as a specific engine. Closing that gap, for every
> engine and without per-engine tuning, is the goal — see [VISION.md](VISION.md).

---

## Download

**Windows 10/11 x64:** grab `EngineLab-<version>-win64.zip` from the
[latest release](https://github.com/zolaski333/EngineLab/releases), extract it
anywhere and run `EngineLab.exe`. No installer and no separate runtime are
needed.

The executable is not code-signed, so Windows SmartScreen may warn about an
unknown publisher: choose **More info → Run anyway**. Every release archive is
built by GitHub Actions from the tagged commit and comes with a SHA-256
checksum.

**Linux x64:** grab `EngineLab-<version>-Linux.tar.gz` from the same
release, extract it (`tar xzf`) and run `./EngineLab` from the extracted
folder. It is built on Ubuntu 24.04 and needs the distribution's ALSA, X11,
OpenGL, FreeType and Fontconfig libraries (`README.txt` in the archive lists
the packages); or build from source (below). Every push compiles and tests
the Linux build, but Windows stays the reference platform: [docs/platforms.md](docs/platforms.md) lists what differs, and why a
figure measured on one platform is not comparable with the other.

Then:

1. pick an engine in the selector at the top of the window;
2. press `A` to switch the ignition on (it toggles), then hold `S` to crank;
3. throttle with `Q` (1 %), `W` (10 %), `E` (20 %) and `R` (100 %);
4. press `D` for an automatic dyno run, `Tab` to cycle the side panel
   (dyno, telemetry, audio, diagnostics).

Large engines (V8, V12) cost the physics thread the most. They run in real time
on the reference PC (Core i5-10600) and may not on a slower one; the realtime
factor is shown in the diagnostics.

New to EngineLab? The [user guide](docs/user-guide.md) walks through every
window, from the first start to the designer, the ECU tables and sound export.

---

## What you can do with it

### Start from 18 engines, or from nothing

![Six catalogue engines in the 3-D view: an inline-four, a crossplane V8, a turbocharged flat-four, a supercharged V12, a five-cylinder radial and a twin-rotor Wankel](docs/media/engines.jpg)

The catalogue has naturally aspirated and turbocharged fours, a V8, a
flat-six, a supercharged V12, motorcycle twins, triples and fours, an inline
five, a TDI diesel, a radial, a two-stroke twin and a twin-rotor 13B, all in
readable, editable YAML.

**New engine…** builds yours: four-stroke, two-stroke or rotary, petrol or
diesel, inline, V, flat, W or radial, up to 32 cylinders or 10 rotors, from
10 cc up. Give a bore and stroke or a displacement; every other value (cams,
pipes, crank, firing order, gearing…) follows from rules fitted to real
engines, each shown with its rule, and you can override any of them.

![The New engine window: an inline seven, with every value and the rule that set it](docs/guide/window-designer.png)

### See inside it

| X-ray | Gas flow |
|---|---|
| ![A turbocharged inline-six in X-ray: camshafts, valves, pistons, crankshaft, turbocharger and charge pipe](docs/media/x-ray.jpg) | ![The gas-flow layer: exhaust pipes coloured by the strength of the pressure pulses inside them](docs/media/gas-flow.jpg) |

Pistons, rods, valves and flames are placed by the simulator itself: 4,000 rpm
on the tachometer is 4,000 rpm on screen. Slow the simulation down (the sound
slows too), strobe or freeze the picture, look at the combustion, the
mechanics or the gas alone, solid or in X-ray, with shadows if you want them.
The intake and exhaust are laid out from the engine's own lengths, diameters
and volumes, turbo, charge pipe and intercooler included.

**Click a part to change it while the engine runs**: exhaust sizes, bore,
stroke and rods, cams, flywheel, injectors, turbo, gearbox, the air. An
**A/B** button keeps two versions to compare by ear.

### Draw its exhaust

![The exhaust designer: four cylinders into a collector, a pipe, a muffler and an outlet](docs/guide/window-exhaust.png)

Drag pipes, collectors, resonators, mufflers, catalysts and X- or H-pipes onto
one another. The system is checked before it reaches the engine (no loops, no
loose ends), and an unusual geometry's cost in computing time is shown first.

### Tune its ECU live

![The ECU tuner docked under the 3-D view: the spark map as a table and as a 3-D surface](docs/media/ecu-tuner.jpg)

Spark, mixture and boost maps, with their 3-D surface and the point the engine
is running at; rev limit, launch control, knock retard, VTEC, anti-lag, pops
and bangs. Edits apply without stopping the engine, also while the dyno holds
a speed, and the tuner then says what each one did to the torque.

### Put it on the dyno, then drive it

![The gearbox view in X-ray: the gears of a manual gearbox, the clutch and flywheel, and the pistons above](docs/media/gearbox.jpg)

- **Automatic dyno**, stepped or as a continuous ramp, with saved runs, curves
  and CSV export.
- **The gearbox you want**: manual, sequential (quickshifter, auto-blipper), dual-clutch
  (with its "fart" on a loaded upshift), automated manual, automatic, and a
  car's or a scooter's CVT, with 1 to 16 gears where there are gears.
- **Launch control of two types**, *Cut* (a hard stammer) or *Retard* (a deep
  growl), with or without a clutch pedal.
- **A vehicle around it**: mass, drag, tyres, grip, load transfer, brakes,
  driven axles, speedometer, trip computer and cruise control.
- **A datalogger** to CSV and a viewer to plot it, in the units you choose.

### Bolt parts on

One click each in the **Equipment** window, all off by default: nitrous (wet or
dry, with its bottle and heater), anti-lag, an active exhaust valve, VTEC cams,
individual throttles, a truck's engine brake and launch control. One to four
turbochargers, a Roots or a centrifugal supercharger, an intercooler, a
blow-off valve. Pushed too far, it knocks, overheats or breaks its own limits.

### Take the sound with you

- **WAV export** at 48, 96 or 192 kHz, 24-bit or 32-bit float, with separate
  stems if you want them.
- **A loop pack for games**: seamless engine and exhaust loops from idle to the
  redline, on and off throttle, laid out for BeamNG's sound configuration.
- **A pass-by run**: the car drives past a trackside microphone, with delay,
  Doppler, air absorption and ground reflection, recorded as heard.
- **One engine file** (JSON or YAML) carries the engine and its ECU maps: send
  it, or drop one on the window to open it.

---

## How it works

- **Gas dynamics first.** Every intake and exhaust duct is meshed and solved in
  quasi-1-D, with signed mass flow at the valves, a thermal wall model and a
  radiation load at the outlet: collectors, junctions, expansion chambers
  (Munjal), porous packing (Delany-Bazley) and catalysts included.
- **The exhaust sound is that pressure**, driven entirely by the simulation: no
  preset, noise source or blowdown oscillator is mixed into that path. Intake,
  structure and forced induction are separate layers you can solo.
- **No two cycles are alike**, and nothing is random: gas dynamics, fuel film,
  wave action and the ECU disturb each other from one cycle to the next.
- **Torque comes from cylinder pressure**, less friction and pumping, on through
  the turbo, the clutch and the gearbox to the wheels. Knock, peak firing
  pressure, over-revving, coolant and oil temperature, altitude and air
  temperature all count.
- **Real time.** The audio callback performs no allocation, no locking and no
  file access; physics telemetry crosses lock-free queues.
- **Scriptable.** The unit-typed `.els` language reloads on save, and the audio
  mix is data (`voicing/*.yaml`), not code. An invalid save keeps the last
  valid engine running.

The details are in the [simulation model](docs/simulation-model.md) and the
[thermoacoustic architecture](docs/thermoacoustic-architecture.md); what it
does not model is in [Known limitations](#known-limitations).

---

## Building from source

Prerequisites on Windows: Visual Studio 2022 with the *Desktop development
with C++* workload, CMake 3.24 or newer, and Git. JUCE, nlohmann/json and
yaml-cpp are fetched by CMake at pinned versions.

```powershell
git clone https://github.com/zolaski333/EngineLab.git
cd EngineLab
cmake --preset windows-vs2022
cmake --build --preset windows-release
```

The application lands in
`out/build/windows-vs2022/src/app/EngineLabApp_artefacts/Release/EngineLab.exe`.

Run the test suite and build the release archive:

```powershell
ctest --preset windows-release
cmake --build out/build/windows-vs2022 --config Release --target package
```

On Linux the prerequisites are GCC 13 or newer (or Clang 17 or newer), CMake
3.24 or newer, Git, and the X11, OpenGL, freetype, ALSA and cURL development
packages; [CONTRIBUTING.md](CONTRIBUTING.md#linux) lists them for apt.

```bash
cmake --preset linux-gcc-release
cmake --build --preset linux-gcc-release
ctest --preset linux-gcc-release
```

The application lands in
`out/build/linux-gcc-release/src/app/EngineLabApp_artefacts/EngineLab`. One
test builds real JUCE components and so needs a display; `ctest` wraps that
one in `xvfb-run` by itself when `xvfb-run` is installed.

The project builds with warnings as errors. Details on the tests, the
deterministic harnesses and sanitizer builds are in
[docs/tests-and-validation.md](docs/tests-and-validation.md).

---

## Controls

**Features off by default…**, in the same `⋯` menu, lists every feature a new engine has off, where to turn
each on and what it is known to cost. Key bindings can be changed from **Key bindings…** in the `⋯` menu of the top bar; `keybindings.json`
rejects unknown actions, duplicates (a binding without Shift also answers its key
with Shift held, so `Q` and `Shift+Q` count as one) and reserved shortcuts (Escape,
Return, F1-F12, Ctrl+S and Ctrl+Shift+S). In a tool window (Fuel, Equipment, Pass-by)
Tab reaches every button and choice; the arrows then change a choice. The **Drive** section of
the left column has a button for every driving action, showing its key. Display
units (km/h or mph, L/100 km or MPG, bar or psi, gauge or absolute...) are chosen
under **Units** in the same menu.

| Input | Default action |
|---|---|
| `A` / hold `S` | ignition on / off / starter |
| `Q`, `W`, `E`, `R` | throttle 1 %, 10 %, 20 %, 100 % |
| `D` / `H` | automatic dyno / hold engine speed |
| `6` | dyno: 250 rpm steps instead of the continuous 500 rpm/s ramp (the default), on / off |
| `F` | full screen |
| `7` | A/B: switch between the two kept versions of the engine |
| `P` / `Tab` | pause / next side-panel tab |
| `I` | show the Dyno tab; again, back to the tab before |
| `Ctrl+M` / `Ctrl+P` | the top bar's menus (Design, Tune, Test, Listen, `⋯`; the arrows walk between them, every window is listed there) / the engine picker |
| `Ctrl+T` | the next layout: engine, engine and ECU tuner, ECU tuner |
| `M` / `,` | next / previous engine view layer |
| `1` to `5` | time scale 0.25×, 0.5×, 1×, 2×, 4× |
| up / down arrow | upshift, downshift (a gear key takes an automatic gearbox back to manual) |
| hold left arrow | brake, building up over about a second (three with `Space` held) |
| right arrow | cruise control: set at the current speed, or cancel |
| `8` | automatic / manual gearbox |
| `9` | datalogger: start / stop a CSV log (Documents/EngineLab logs) |
| `0` | a truck's engine brake: next stage, then off |
| `-` | active exhaust valve: automatic, shut, open |
| hold `=` | nitrous push button (kit armed, push button on) |
| hold `Y` or `Shift` | declutch; `T` / `U` adjust the setpoint |
| `;` | next exhaust acoustic preset |
| wheel / drag / right-drag | zoom, orbit and pan the 3-D engine view |
| double-click | back to the selected camera view |

Holding `G`, `Z`, `X`, `C`, `V`, `B`, `J`, `K`, `L`, `O`, `N` or `Space` while
scrolling adjusts, respectively, the speed hold, volume, convolution, noise
bands, mix layers, simulation speed and fine throttle.

---

## Building and modifying an engine

Three levels are deliberately kept separate, from the most structural to the
lightest:

1. **JSON / YAML** describes the whole engine. Applying it replaces the
   simulation instance and resets its dynamic state.
2. **An `.els` script** picks a preset or a base file, then applies unit-typed
   changes. The application watches the file and hot-reloads it.
3. **The ECU tuner** publishes a calibration without replacing the runtime: a
   validated cell reaches the ECU on its next evaluation, with the engine still
   running.

An ECU change keeps the engine, its speed and its thermal state; changing
displacement, topology or geometry requires a new instance and starts from the
initial state. Reloads from the live script, the JSON editor and the exhaust
designer reuse the same ECU store, so the maps and the tuner window stay
active.

The **Exhaust designer** works on a copy of the engine: generate a starting
network, add and configure its components, connect the nodes, assign every
cylinder and **Validate and apply** (refused during a dyno run). **Export
engine…** in the **Design** menu then saves the engine to JSON or YAML.

Two example scripts are ready to import: `examples/street-turbo.els` and
`examples/physical-audio-lab.els`.

---

## Measure, don't guess

EngineLab ships deterministic harnesses used as instruments, not only as
regression tests: each makes a physical quantity observable and comparable
against the literature or a real recording.

| Harness | What it measures |
|---|---|
| `AudioRenderHarness` | renders the real real-time path offline: RMS, crest, DC, per-band spectral balance, exhaust-chain RT60 |
| `GeometrySensitivityHarness` | does changing the exhaust change the sound? — timbre per third octave, one factor at a time |
| `AbClipRenderer` | loudness-matched blind A/B clips against real recordings or another engine |
| `RealtimeBudgetHarness` | realtime factor: simulated seconds per wall-clock second, on the real runtime thread |
| `CombustionPhasingTests` | LPP, CA10-50-90 and IMEP across an rpm sweep |
| `PhysicsPerfHarness` | gas-exchange trace at crank-degree resolution, on both sides of the valve |
| `CyclicVariabilityHarness` | COV(IMEP) per cylinder, at held engine speed |
| `DynoSweepHarness` / `UserDynoHarness` | torque and power curves, CSV export |
| `DriveScenarioHarness` | a driving complaint as a rerunnable timeline (pedals, gears): per-gear ratio, 0-100 km/h, limits |
| `AfterfireHarness` | the shape of overrun heat release, and its real effect on the audio |
| `ThermalHarness` | coolant and oil temperatures over repeated dyno passes, tied to the power lost from pass to pass |
| `ExhaustFlowBench` | an authored exhaust under a steady mass flow, engine removed: is the back-pressure the pipes' or the pulses'? |
| `IntakeDuctBench` | bit-exact fingerprint of the duct solver: proves an optimisation is not a physics change |
| `SceneExport` | the 3-D scene of catalogue engines as JSON (meshes, duct centrelines and radii, ports, engine solids, route check issues), to inspect the laid-out ducts outside the app; prints the issue counts per engine |

Every instrument has a line in
[tests and validation](docs/tests-and-validation.md#instruments). Reference
figures come from engine and acoustics literature or from real recordings,
never from the simulator's own output.

---

## Documentation

The [documentation index](docs/README.md) lists every guide. The main entry
points:

- [User guide](docs/user-guide.md) — using the application, end to end;
- [VISION.md](VISION.md) — what EngineLab is for and how success is judged;
- [Architecture](docs/architecture.md) and
  [simulation model](docs/simulation-model.md);
- [Physical thermoacoustic architecture](docs/thermoacoustic-architecture.md);
- [Custom exhaust systems](docs/custom-exhaust.md),
  [the `.els` DSL](docs/engine-scripting.md) and
  [the ECU tuner](docs/ecu-tuning.md);
- [Measurement journal](docs/journal.md) — current results, short entries;
- [CHANGELOG.md](CHANGELOG.md).

Working on the code with an AI agent? [.claude/CLAUDE.md](.claude/CLAUDE.md)
holds the working rules, build notes and verified traps of this repository.

---

## Known limitations

- petrol and direct-injection diesel rely on global, semi-empirical
  combustion models; two-stroke engines (petrol, piston-ported) run on a
  finer real-time exhaust mesh (100 mm cells) so the expansion chamber works,
  but still fall short of their maker's torque (the RD350LC-like twin makes
  29-33 N.m at 8,000 rpm against 37-40, though 34 kW at 9,000 rpm against
  the maker's 34.5);
- a rotary's port timing is Mazda's, but its port areas are estimated and it
  has no variable intake (the 13B's three ports are one): the 13B makes 10 % more than Mazda's torque at
  5,500 rpm and 8 % less power at 8,500. A rotary is petrol-only and the 2-D
  cutaway draws its faces as pistons;
- 0-D cylinder chambers and low-band quasi-1-D networks — this is not 3-D CFD;
- audible propagation is linear and plane: transverse modes, 3-D bends and the
  mean-flow correction of radiation are not resolved;
- at most 32 cylinders (exhaust and intake paths are not capped: one a
  cylinder at most); physics time grows with
  cylinders and engine speed, so on the reference machine a 12-cylinder sport
  car is at the real-time limit and a W16 at half of it;
- a designed engine has a template ignition curve (not calibrated to best
  torque), the default voicing, and has been compared with its maker's
  figures only for the 15 catalogue engines rebuilt from their datasheets; a
  sport-motorcycle design of 125 cc or less idles near 2,000 rpm (its cams'
  overlap), and 10 cc is the smallest engine (no largest: a 193 L marine
  six and a 71 L 28-cylinder radial design and run);
- the exhaust designer lays its canvas out automatically (a node is not
  placed by hand) and has no IR picker — the IR stays editable in JSON/YAML;
- structural modes stay estimated per engine family until sourced measurements
  are supplied;
- the 3-D view lays the exhaust and intake out automatically: lengths,
  diameters and volumes are the configured ones, but the routing is invented
  (a pipe that must span more than its length is drawn longer), and the
  pressure waves shown on it are the real-time gas solver's, whose cells are
  about 0.36 m long on a four-stroke and 0.10 m on a two-stroke (see
  [the architecture document](docs/architecture.md#gas-field-on-the-ducts));
- Windows is the reference platform. Linux is built and tested on every push,
  its GUI has not been checked on screen, and an unprivileged Linux run cannot raise the physics thread, so its
  real-time factor can read lower for the same engine
  (see [docs/platforms.md](docs/platforms.md)); macOS is not built at all;
- large engines (V8, V12) are expensive for the physics thread: the largest of
  the catalogue have a margin on the reference PC, a slower one may not follow.
  The application shows its realtime factor so that cost is visible.

---

## Contributing

Contributions are welcome — see [CONTRIBUTING.md](CONTRIBUTING.md) and the
[code of conduct](CODE_OF_CONDUCT.md). Two rules matter most:

- the project builds with **zero warnings**, and a green PR means a full green
  `ctest`;
- measurement beats code reading: if a change touches physics or audio, include
  the output of the matching harness, before and after.

**Help wanted:**

- **Recordings of real engines at a known engine speed**, no code needed:
  see [contributing a recording](CONTRIBUTING.md#contributing-a-recording).
  They are what the sound is measured against.
- **A macOS build**: Linux landed in October 2026, macOS has not. Everything
  that is platform-specific is collected in
  [docs/platforms.md](docs/platforms.md).
- **Linux desk testing**: the Linux build is green in CI, but nobody has yet
  reported back on the window, the audio device or the 3-D view there.
- Issues labelled
  [good first issue](https://github.com/zolaski333/EngineLab/labels/good%20first%20issue)
  are scoped for a first contribution.

---

## Acknowledgements

EngineLab owes its existence to
**[Engine Sim](https://github.com/ange-yaghi/engine-sim)** by **AngeTheGreat**
(Ange Yaghi): that project showed that a simulated engine could be *heard*, and
it is the direct inspiration for this one. The exhaust impulse responses in
`assets/ir/` come from it under the MIT license (© 2022 Ange Yaghi); see
[assets/ir/README.md](assets/ir/README.md).

The real recordings used for A/B listening are CC0 field recordings, credited
in [references/real-engine-audio/manifest.json](references/real-engine-audio/manifest.json).

Built with [JUCE](https://juce.com/),
[nlohmann/json](https://github.com/nlohmann/json) and
[yaml-cpp](https://github.com/jbeder/yaml-cpp).

---

## License

EngineLab's source code is released under the MIT license — see
[LICENSE.md](LICENSE.md). The prebuilt binaries also contain third-party code
under its own terms, notably JUCE; see
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
