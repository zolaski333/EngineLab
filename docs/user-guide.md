# EngineLab user guide

For someone who has downloaded a release archive and never used EngineLab.
It follows the order you will need things: start an engine, measure it, drive
it, listen to it, change it, save it, export its sound, and what to do when
the computer cannot keep up. Every key below is the default; **⋯ > Key
bindings…** changes them.

Contents: [Install](#install-and-first-launch) ·
[The window](#the-window) · [Start an engine](#start-an-engine) ·
[Pick an engine](#pick-a-catalogue-engine) · [Dyno](#the-dyno) ·
[Drive](#drive) · [Listen](#listen) · [Change the engine](#change-the-running-engine) ·
[New engine](#design-a-new-engine) · [Exhaust designer](#the-exhaust-designer) ·
[Turbo](#turbochargers) · [Equipment](#equipment-optional-parts) ·
[ECU tuner](#the-ecu-tuner) · [Files](#save-load-and-share-engines) ·
[Export sound](#export-sound-offline-renders-and-loop-packs) ·
[Settings](#settings) · [Performance](#performance-and-the-real-time-factor) ·
[Troubleshooting](#troubleshooting)

## Install and first launch

**Windows 10/11 x64.** Download `EngineLab-<version>-win64.zip` from the
[releases page](https://github.com/zolaski333/EngineLab/releases), extract it
anywhere and run `EngineLab.exe`. There is no installer; the Visual C++
runtime ships in the folder. The executable is not code-signed, so SmartScreen
may say the publisher is unknown: **More info > Run anyway**.

Keep the folders next to the executable: `engines/` (the catalogue),
`parts/` (cams, exhausts, fuels, gearboxes, vehicles), `voicing/` (the audio
mix), `assets/` (impulse responses), `examples/` and `tools/` (the
command-line audio renderers). Without `engines/` and `parts/` beside it (or
one folder up), the program falls back on its built-in engines.

**Linux x64.** `EngineLab-<version>-Linux.tar.gz`, `tar xzf`, then
`./EngineLab`. `README.txt` in the archive lists the packages it needs. Linux
builds and passes the tests on every push, but nobody has checked its window
on screen yet; Windows is the reference.

On the first launch the window opens at 1440 × 860 on the second catalogue
engine (the 2JZ-GTE-like turbo six), ignition off. If an engine file could not
be read, a message lists it (*Not loaded*, *Corrected*, *Not read*, see
[Files](#save-load-and-share-engines)); the other engines load normally.

## The window

![The main window during a dyno run](guide/main-dyno.png)

- **Top bar**: the engine plate (name and specification; click it to pick an
  engine), the menus **Design**, **Tune**, **Test**, **Listen** and **⋯**,
  then the lamps: IGN, CRANK, RUN, DYNO, BOOST, LIMIT, KNOCK, FAULT, LOG, B
  (A/B version B running) and PAUSE. Hover a lamp for what it means.
  `Ctrl+M` opens the menus (the arrows walk between them), `Ctrl+P` the engine
  picker.
- **Left column**: *Engine* (ignition, starter, dyno), *Throttle* (a slider
  and preset buttons), *Drive* (speedometer, gear, trip computer, a button for
  every driving action with its key) and *Calibration trims* (click the
  heading to open it). It scrolls when the window is short.
- **Centre**: the 3-D engine, its overlays (layers, views, X-ray/solid,
  simulation speed, stroboscope, the gear-wheel settings button) and, below,
  the readout strip.
- **Right**: the side panel, with the tabs **Dyno**, **Telemetry**, **Audio**
  and **Diagnostics** (`Tab` steps through them; `I` jumps to Dyno and back).
- **Status bar**: the first fault (or *No fault detected*), *Physics real-time
  ×N.NN*, the simulation speed, the impulse-response state, and the counters
  `overruns · RT drops · late audio · audio queue`. At its right end, the
  window's layout: **Engine**, **Engine + ECU** or **ECU** (`Ctrl+T`).

Every window and file command is in the top-bar menus:

| Menu | Entries |
|---|---|
| Design | New engine…, Exhaust designer…, Equipment…, Vehicle…, Save engine (Ctrl+S), Save engine as… (Ctrl+Shift+S), Delete saved engine…, Import engine…, Export engine…, Edit engine JSON…, Reload engine (Enter) |
| Tune | Engine alone / Engine and ECU tuner / ECU tuner alone (Ctrl+T), ECU tuner in its own window…, Fuel…, Switch to version B / Back to version A (7) |
| Test | Start dyno run / Cancel dyno run (D), Export dyno CSV…, Start / Stop the datalog (9) |
| Listen | Audio workshop…, Pass-by… |
| ⋯ | Key bindings…, Units, Full screen (F) |

![The Design menu](guide/menu-design.png)

While a dyno run is going, the commands that would replace the engine (New
engine, Exhaust designer, Import, Edit JSON, Reload, the ECU's own window) are greyed out
or refused with *Change rejected: Stop the dyno before…*.

## Start an engine

1. Press `A`: the ignition (and injection) toggles on, the IGN lamp lights.
   Press `A` again to switch it off. (It is a toggle, not a key to hold.)
2. Hold `S` (or the *Starter* button) until the RUN lamp lights, then let go.
   Until an engine has once run on this computer, the engine view shows these
   steps with your own keys.
3. Throttle: hold `Q` (1 %), `W` (10 %), `E` (20 %) or `R` (100 %) for a
   momentary opening; the throttle shuts when you release the key. The preset
   buttons in the left column set the throttle and leave it there; the slider
   sets any value. Hold `Space` and turn the mouse wheel to move it in fine
   steps.

The engine starts in neutral, with no load: it revs freely. It idles on the
idle target of its ECU tables (see [ECU tuner](#the-ecu-tuner)). `P` pauses
the simulation; `1` to `5` set the time scale (0.25×, 0.5×, 1×, 2×, 4×): the
sound slows down or speeds up with it.

## Pick a catalogue engine

Click the engine plate (or `Ctrl+P`). The list holds the catalogue (18
engines: road and turbo fours, a six, a crossplane V8, flat engines, a V12,
motorcycle twins, triples and fours, a five-cylinder radial, a diesel, the
RD350LC-like two-stroke twin and the 13B-like twin-rotor), then **My
engines** (the ones you saved), then **Not loaded** (files that failed; pick
one to see why). `F1` to `F12` select the first twelve directly. An engine you
changed and left shows *• edited*: your edits wait for it until you quit.

Choosing an engine replaces the running one (speed, temperatures and dyno
run start over). It is refused during a dyno run.

![The RD350LC-like two-stroke, ignition on](guide/two-stroke.png)
![The 13B-like rotary, ignition on](guide/rotary.png)

## The dyno

The dyno is a brake on the crankshaft: the vehicle is disconnected while it
runs, and the dyno drives the throttle itself.

- `D` (or *Start dyno* in the left column, or **Test > Start dyno run**)
  starts a run; `D` again cancels it. The engine does not need to be running
  first: the run prepares the engine and says *Preparing → N rpm*.
- **Continuous ramp** is the default: full throttle while the brake lets the
  speed climb at 500 rpm/s. `6` switches to **steps** (*Steps · 250 rpm*: the
  brake holds each step until it is measured) and back.
- The sweep runs from max(1,000 rpm, idle + 400 rpm; 1,800 rpm on one or two
  cylinders) to the lower of 0.95 × the limit and the limit − 300 rpm, where
  the limit is the lower of the redline and the rev limiter (or the rev
  limiter you set in the ECU tables, above or below the redline). A run stops
  after 60 s at most, but a held speed lasts until you end it.
- `H` switches **hold** on and off: the brake holds one speed (2,500 rpm at
  first). Hold `G` and turn the wheel to move it by 100 rpm.

The **Dyno** tab shows the run's status, the curves (solid torque, dashed
power), the peak torque and power, and **Saved runs**: every finished run,
which you can select, rename, recolour, hide or delete. **Test > Export dyno
CSV…** (or the CSV button) writes the selected run, or the current one, as a
semicolon-separated file (schema `enginelab-dyno-v3`) with torque, power,
AFR, lambda, volumetric efficiency, flows, BSFC, pressures, temperatures,
spark advance and the corrected figures. A run the brake could not hold ends
with *Stopped · brake could not hold…* in amber.

While a run is going, changing the engine, its exhaust, its fuel or an A/B
switch is refused, and so are the ECU tables during a sweep. A held speed takes
[their edits](#the-ecu-tuner); its run is then marked *tuning* in the list and
`#tuning_edits` in the CSV.

## Drive

The **Drive** section of the left column has a button for each of these,
with its key on it.

| Action | Key |
|---|---|
| Shift up / down (from neutral, up is first gear) | up / down arrow |
| Clutch pedal, held | `Y` or `Shift` (or the *Clutch* button); `T` / `U` move its setpoint |
| Brake, building up over about 1 s (3 s with `Space` held) | hold left arrow |
| Cruise control: set at the current speed (from 30 km/h) or cancel | right arrow |
| Automatic gearbox on / off (a gear key takes it back to manual) | `8` |
| Trip computer reset | the *Reset trip* button |
| Datalog to CSV in `Documents\EngineLab logs`, start / stop | `9` |

The vehicle's figures (mass, drag, frontal area, tyres, grip, driven axle,
wheelbase, centre of gravity, brakes) are in **Design > Vehicle…**: type a
figure and press Enter, the running engine takes it. The fuel in the tank,
its octane and properties are in **Tune > Fuel…** (*Apply* puts it in the
tank, refused during a dyno run).

## Listen

**Where the microphone is.** By default the sound is heard from the camera:
orbit (drag), pan (right-drag) or zoom (wheel) the 3-D view and the sound
changes with it; double-click goes back to the chosen view. The view settings
(gear button) turn *Microphone on the camera* off, back to the engine's own
listener.

**The view's controls.** Layers *All / Combustion / Mechanical / Gas flow*
(`M` and `,` step through them), views *Front / Side / 3/4 / Exhaust /
Gearbox*,
*X-ray / Solid*, simulation speed *0.25x / 0.5x / 1x* (the sound slows too),
and *Live / Strobe 1:50 / Strobe 1:250 / Freeze* (the picture only: the
engine and its sound do not change).

**The mix.** The **Audio** tab shows the levels. Hold a key and turn the
wheel to change one: `Z` volume, `X` measured impulse-response send (only
when the engine's file loads an IR), `C` treble gain, `K` exhaust, `L`
intake (and turbo), `O` structure/mechanical. `V` (low noise), `B` (high
noise) and `J` (direct combustion) only act on an engine without a physical
intake or exhaust graph; on the others the tab shows them unavailable, as `;`
(exhaust preset) is. `N` and the wheel change the simulation rate.

**A/B.** `7` (or **Tune > Switch to version B**) keeps the current engine as
version A and runs a copy, B; edit B, then `7` switches back and forth by ear.
Choosing another engine forgets both.

**Pass-by.** **Listen > Pass-by…** drives the car past a trackside microphone:
pick a program (*Standing start*, *Acceleration*, *Constant speed*, a lift at
the microphone), the ground (*None*, *Asphalt*, *Gravel*, *Grass*, *Snow*)
and the level (*Real*, as far away is really quieter, or *Normalised*), then
**Start**. **Record WAV** saves the next run as heard to
`Documents\EngineLab recordings`. **Stop** gives the pedals back. Not during a
dyno run. The view settings also offer a *Trackside microphone* that loops the
car past at its own speed; it is off at every start.

**Afterfire (pops and bangs on overrun) is off** on every engine when it
loads. Only the **Audio workshop** (Listen menu) turns it on, for the engine
running. Its physics sliders shape the pops: *Pops per second*, *Overrun air*
(more is louder) and *Pop burn time* (shorter is sharper). Lift off above
2,500 rpm with a warm exhaust.

## Change the running engine

Click a part in the 3-D view: an inspector opens beside it with the part's
figures and, for many parts, a **TUNE** block you can edit while the engine
runs: exhaust lengths and diameters, bore and stroke, rods, cams, valves,
the crank and flywheel, injectors, throttles, intake runners and plenum,
the airbox and inlet duct, the turbo, the gearbox, the air (altitude and
temperature). Changes that the running engine can take are applied live;
others restart it (speed and temperatures start over). The inspector's
*Reset* button goes back to the values the part had when you selected it. The
camera stays where you left it, even when the engine restarts.

The gearbox shows only what its type has: a clutch time and a torque lift on a
manual, the ignition cut on a quickshifter, the hand-over and its spark
retard on a dual clutch. A CVT has its two end ratios and the engine speeds it holds
foot-light and flat out. A scooter's CVT has its rollers' mass (lighter ones
let the engine rev higher), its rear spring and the speed its clutch bites at.
The crankshaft has the starter's speed.

**Design > Edit engine JSON…** shows the whole engine file and applies it the
same way. Every change shows the amber lamp on the engine plate until you save
(see [Files](#save-load-and-share-engines)).

## Design a new engine

**Design > New engine…** builds an engine from what it is; every other value
follows from rules fitted to real engines.

![The New engine window](guide/window-designer.png)

1. **Engine** page: name, *Cycle* (*Four-stroke*, *Two-stroke*, *Rotary
   (Wankel)*), fuel (*Petrol*, *Diesel*), *Built for* (road or sport car,
   road, sport or cruiser motorcycle, aircraft, truck), layout (*Inline*,
   *V*, *Flat (boxer)*, *Radial*, *W / several banks*), cylinders (or rotors),
   bore and stroke *or* a displacement, induction (*Natural*,
   *Turbocharged*, *Supercharged*, *Centrifugal supercharger*), boost and the
   number of turbochargers (1 to 4), firing order, crank pins and offsets,
   redline, rev limiter, idle, compression ratio.
2. **Intake & fuel** page: fuel system (*Port injection*, *Direct
   injection*, *Carburettor*, or *Automatic*: what the engine has in the
   world), air intake (*Airbox*, *Pod filter*, *Open trumpet*), throttles (one
   for the engine, one per cylinder in the runners, or one per cylinder on
   the plenum), throttle and runner sizes, plenum, airbox and snorkel,
   injection window, carburettor jets and venturi.
3. **Exhaust** page: the system (*Single*, *Dual*, *Dual with an H-pipe*,
   *Dual with an X-pipe*), the silencer (*Packed box*, *Straight-through*,
   *None*) and every length and bore, from the header primaries to the tip.
4. A grey value is the rule's; type over it to set it. **Advanced** lists
   every value with who set it (*rule* or *you*) and the rule; *Set* and
   *Rule* change one.
5. **Build and run** first runs the design off screen for a few seconds: it
   checks that this computer keeps it in real time, then measures its
   knock-limited spark. If the physics runs under 1.14 × real time, *Not real
   time* says at what speed and how fast; **Build anyway** or **Back** (fewer
   cylinders or a lower redline bring it back). The engine is then running and
   saved under **My engines**.

Per cycle:

- **Two-stroke**: piston-ported, crankcase-scavenged. *Two-stroke intake*
  chooses *Reed on the crankcase*, *Cylinder port with a reed* or *Cylinder
  port (piston port)*; the Exhaust page sets the *Expansion chamber* length. A
  two-stroke takes no turbo or supercharger (its crankcase pumps) and no
  active exhaust valve. It runs on a finer exhaust mesh (100 mm cells) and
  still reads 18-27 % under its full-load torque at real-time resolution.
- **Rotary**: counted in rotors and sized by its displacement as Mazda counts
  it (a 13B: 2 rotors, 1.3 L, the default when you pick *Rotary*), or by its
  rotor radius R, eccentricity e and width b. Petrol only.

A designed engine has a template ignition map (not calibrated to best
torque) and the default voicing.

## The exhaust designer

**Design > Exhaust designer…** edits the exhaust as a graph, on a working
copy: nothing reaches the engine until **Validate and apply**.

![The exhaust designer](guide/window-exhaust.png)

1. Pick a path (one per bank or per system) in the *Exhaust path* list.
   **+ PATH** moves the chosen cylinder into a new path; **- PATH** joins its
   cylinders to another one (*Join with a Y junction* or *Rebuild as one
   N-into-1 collector*); **Move** moves one cylinder between paths. A path
   without a graph gets one from **Generate from legacy**.
2. Add parts (*Pipe*, *Collector*, *Splitter*, *Resonator*, *Muffler*,
   *Catalyst*, *Outlet*, *X-pipe*) and set their figures in *Component
   properties*, then **Update component**.
3. Connect them in flow order: drag from a cylinder or a part onto another
   part on the flow view, or use *From* / *To* and **Connect**. Right-click a
   part to replace it with another type, delete it, or (four-stroke only) put
   an active valve on it. Right-click a cylinder to disconnect it.
4. **+ H-PIPE** and **+ X-PIPE** join the two banks' pipes in one click;
   **- H/X** takes one off.
5. **Undo** / **Redo** (Ctrl+Z, Ctrl+Y) step through the working copy's
   edits. **Validate and apply** checks the whole graph (no loop, no loose
   branch, every cylinder assigned) before anything changes.

A change that only resizes parts is taken by the running engine; adding or
removing a part or a connection restarts it. **On a rotary**, a rotor's three
faces share one port: drop the rotor on a collector. **On a two-stroke**, the
expansion chamber is a run of pipes whose inlet and outlet diameters differ
(cones); no active valve is offered. Every part shorter than about 50 mm sets
the time step of the whole exhaust and can take the engine below real time.
[Custom exhaust systems](custom-exhaust.md) has the full reference.

## Turbochargers

- **New engine**: choose *Turbocharged*, the boost and 1 to 4 turbochargers.
- **On any four-stroke** that is not supercharged: click an exhaust pipe in
  the 3-D view; its inspector offers *No turbo / Turbo*. *Turbo* fits one
  sized for the engine on each path's collector and restarts it. The ignition
  map stays the engine's own, so a high-compression engine may knock under
  boost.
- **Click the turbo** for its state (shaft speed, map position, surge or
  choke, wastegate opening, powers) and its TUNE block: *Wastegate opens at*
  (it moves the ECU's boost table by the same step), turbine flow area,
  intercooler, blow-off valve, number of turbochargers, rotor inertia, design
  shaft speed. Two options are **off by default** and switched on there:
  *Surge (flutter): 1 on* and *Radial turbine flow: 1 on*.

The boost the wastegate holds, by engine speed, and an overboost cut (off by
default) are ECU tables (next sections).

## Equipment (optional parts)

**Design > Equipment…** fits each optional part in one click, with its
settings and a line saying what it is doing or waiting for. **Every part is off on a catalogue
engine**: none is fitted, except anti-lag, which a turbocharged petrol engine
carries switched off (the *Anti-lag off* button in Drive). An engine without
these parts runs and sounds as before.

![The Equipment window](guide/window-equipment.png)

| Part | Fitted with | Then |
|---|---|---|
| Nitrous | *Fit a kit...* (100 hp wet shot, 10 lb bottle, disarmed) | arm it with *Nitrous* in Drive; with *Push button* on, it sprays only while `=` is held |
| Active exhaust valve | *Fit a bypass valve* | *Automatic / Shut / Open* here, in Drive, or `-` |
| Engine brake | *Fit an engine brake* (four-stroke) | `0` steps through its stages, then off |
| Throttles | one for the engine, one per cylinder on the plenum, one in each runner (four-stroke); how fast the plate moves: *Default, 0.1 s*, *Own lags* (opening and closing, in seconds), *Instant* | taken live |
| VTEC | *Fit VTEC cams* (not on a two-stroke) | *VTEC on / off*, engagement speed, hysteresis, minimum throttle |
| Anti-lag | turbocharged petrol only | *Rally* or *Launch*; on/off here or in Drive |
| Launch control | set a launch speed (0 = off); *Cut* (a hard stammer) or *Retard* (a deep growl: lit late, some firings burning in the exhaust, which spins a turbo up; not on a diesel) | holds that speed standing in gear under throttle; without a clutch pedal (dual clutch, automated manual, CVT), hold the brake and the throttle, then let the brake go |

## The ECU tuner

It edits the engine's calibration while it runs: the engine keeps its speed
and temperatures. **Engine + ECU**, at the right end of the status bar, docks
it under the 3-D engine (drag the bar between them); **ECU** gives it the whole
place; **Detach** puts it in a window of its own. `Ctrl+T` steps through the
three layouts, and the choice is kept.

![The ECU tuner on its spark page: the table, its relief and the operating point](guide/window-ecu.png)

- One tab a theme: *Spark* (on a diesel, *Injection*), *Mixture*, *Boost*
  (turbo), then pages of single settings: *Limits* (rev limiter, launch,
  overboost cut, idle target, knock control), *VTEC*, *Anti-lag*, *Pops*.
- The map is a table with its 3-D surface beside it. Click the surface to
  select a cell, drag to turn it. The button that reads **Table + 3-D** shows
  one alone, or the curves.
- The dot is where the engine runs. Load is the manifold pressure over the
  ambient. The load rows your engine never reaches are folded away:
  **+4 rows** shows them.
- The line over the map says what the ECU applies here and why it is not the
  map's value: knock, a hot engine, a gear change, nitrous...
- Select cells: click one, drag or shift-click for a block, ctrl-click for one
  more. A number typed then goes into every selected cell at Enter.
- Or change the selection with **-** / **+** (one step), **-5 %** / **+5 %**,
  **Smooth**, **Interpolate**, or a number of your own and **Set**, **Add** or
  **%**. **Undo** / **Redo** keep 200 steps.
- Docked, the keyboard is shared: click a cell and the digits and arrows edit
  the map while the letters (throttle, starter, clutch) still drive the
  engine. **Escape**, or a click on the engine, gives it every key back.
- The throttle you set with the slider or a preset button stays open while you
  edit; one held by `Q` `W` `E` `R` shuts when you click in the ECU window.
- AFR is shown in the fuel's own ratio (E85, methanol...).
- **Save** writes the tables to a `.ecu.json` file; **Load** reads one (2 MiB
  at most); after either, the file is watched and an outside edit is taken
  within a tenth of a second. **More** has the rest: reload, CSV, what a moved
  breakpoint does, the trace.
- **Tune on the dyno**: press `H` (hold), start the dyno, and edit. The line
  over the map says what the last edit did to the torque, and all of them
  together: green gained, amber lost. Give it two seconds after an edit. The
  dyno holds full throttle, so work on the cells around the ring.
  During a sweep the tables are locked.

The left column's *Calibration trims* add an AFR trim (−3 to +3; on a diesel,
a smoke-limit trim from 0 to 15) and a spark trim on top of the tables.
These tables are for the simulation only: never flash them into a real car.
[ECU tuner and calibration format](ecu-tuning.md) has every key.

## Save, load and share engines

- **Save engine** (`Ctrl+S`) and **Save engine as…** (`Ctrl+Shift+S`) save
  the engine as it runs (every part, setting and the ECU tables) to
  `%APPDATA%\EngineLab\engines\<name>.json` and list it under **My engines**.
  A name must not be a catalogue engine's. **Delete saved engine…** moves the
  file to the recycle bin; the running engine keeps running.
- **Export engine…** writes one file, JSON or YAML, with its ECU tables
  inside, to share. **Import engine…** opens a `.json`, `.yaml`, `.yml`,
  `.els` or `.engine` file; dropping one on the window does the same, and a
  dropped `.ecu.json` loads ECU tables only. Files over 2 MiB are refused.
  An imported engine named like one in the menu runs as *… (imported)*.
- **Unsaved edits**: the plate shows an amber lamp. Switching engines keeps
  each engine's edits for the session. **Reload engine** (`Enter`, which reads
  the file again), importing over them, or quitting (`Escape` or the window's
  close) asks before it drops them. They are also copied every 30 seconds to
  `%APPDATA%\EngineLab\recovery`: after a crash, the next start offers to
  restore them.
- **Versions.** Every file carries its schema (`schema_version`, 10 in this
  release) and the version that wrote it (`enginelab_version`). This version
  reads schemas 1 to 10. A file from a newer EngineLab with a newer schema is
  refused, saying which version wrote it: update EngineLab to open it.
- **Settings this version does not read** (a newer version's, or a typo) do
  not stop a load. After an import the engine runs and *<file>: loaded, not as
  written* lists them, one per line, with any value that was clamped into
  range (*Corrected: …*). They change nothing in the engine, and **saving it writes them
  back** where they stood, so a newer version finds them again; those of a
  list (the cylinders) only while it keeps its length. The
  same notice appears as *Keys not read* after **Edit engine JSON…**, as
  *Not read:* lines in the startup report for saved engines, and as warning
  ES310 for a `.els` script's base file.
- **`.els` scripts** start from a catalogue engine or a file and change it in
  typed units; an imported script is watched and reloaded on every save (a
  structural reload: the engine restarts; a script with errors keeps the last
  valid engine running). See [`.els` engine scripts](engine-scripting.md) and
  `examples/`.
- The catalogue files in `engines/` are plain YAML; `voicing/` is reloaded
  while the program runs.

## Export sound: offline renders and loop packs

**Listen > Audio workshop…** holds the real-time mix (faders, *Mute* and
*Solo* per source), the afterfire switch and two exports. Both run on a copy
of the engine and keep working during a dyno run.

![The Audio workshop](guide/window-audio.png)

- **Offline HQ render**: 48, 96 or 192 kHz, *PCM 24 bits* or *Float 32
  bits*, master alone or *Master + exact stems + order map*; the *Default*
  scenario (start, idle, full-load rev-up, rev limiter, deceleration) or your
  own *Scenario JSON...*. **Choose folder and export** writes into a new
  time-stamped sub-folder; **Cancel** stops it; **Open folder** shows it. The
  same render is `tools\EngineLabOfflineAudioExporter.exe` on the command
  line ([offline rendering](offline-hq-rendering.md)).
- **Loop pack for games...**: seamless on-load and off-load loops from idle
  to the dyno's ceiling, every 250, 500 or 1,000 rpm, an `engine` and an
  `exhaust` layer, 48 kHz mono 24-bit WAV with loop markers, optionally
  `+ OGG`, and `loop-pack.json` with each loop's measured speed and the
  cylinder count to declare (laid out for BeamNG's sound configuration;
  [audio workshop](audio-workshop.md)).
- A pass-by can be recorded too (**Record WAV**, see [Listen](#listen)), and
  the view settings' *Save the view as a PNG…* captures the 3-D view.

## Settings

- **⋯ > Key bindings…**: a JSON list of actions and keys (JUCE key
  descriptions). **Apply** (or `Ctrl+Enter`) refuses unknown actions,
  duplicates (a key without Shift also answers with Shift held) and reserved
  keys (Escape, Enter, F1-F12, Ctrl+S, Ctrl+Shift+S).
- **⋯ > Units**: a preset (*Metric*, *Metric (bar, PS)*, *US*, *UK*) or one
  unit per quantity, pressures gauge or absolute.
- **⋯ > Full screen** (`F`).
- **⋯ > User guide…** is this page (the archive holds it in `docs/`); **Open
  your EngineLab folder** shows the folder below; **About EngineLab…** gives
  the version, the licence and the third-party notices.
- **View settings** (the gear button on the 3-D view): renderer (*3-D (GPU)*
  or *2-D cutaway*), frame-rate cap (30, 60 (default), 120, 144, 240 fps,
  Unlimited), VSync, motion blur, anti-aliasing, *Shadows* (off by default: up
  to twice the graphics card's work), *Exhaust waves* (*Standard*:
  360 mm cells, 100 mm on a two-stroke; *Fine*: 180 mm cells on a
  four-stroke, slower), *Pressure waves* on the ducts (*Hidden* by default,
  *Pulsation strength*, *Live pulses*), the camera and trackside microphones,
  and the PNG capture.
- These are kept in `%APPDATA%\EngineLab\` (`keybindings.json`, `units.json`,
  `view.json`), beside the saved engines.

**Accuracy profiles.** The application always runs the real-time resolution
(*realtime*). The finer profiles (*balanced*, *engineering*,
*high-precision*: each halves every cell, coupling interval and crank step
of the one before) are measurement tools: the `--accuracy` flag of
`EngineLabDynoSweepHarness`, `EngineLabPressureProbeHarness` and
`EngineLabRealtimeBudgetHarness`, built from source and not in the release
archive. They run slower than real time. In the application, the only
resolution choice is *Exhaust waves* above.

## Performance and the real-time factor

The **real-time factor** is how many simulated seconds the physics thread
delivers per second of wall time, averaged over a quarter of a second. At
1.00 the engine runs as it should. It cannot read above 1.00 in the
application (the thread waits for the clock), and a deliberate time scale or
a pause does not lower it. Below 1.00 the whole simulation is in slow motion:
the controls answer late, and the sound goes dull, then silent, because the
cylinder pressure that drives the exhaust sound is produced slower than the
audio plays it. The status bar's *Physics real-time ×N.NN* turns amber below
0.95.

The **Diagnostics** tab lists, under *Physics and real-time counters*, what
to look at on a slow PC:

| Line | Meaning |
|---|---|
| Real-time factor | as above |
| Audio device / synthesis | the device's rate and the 48 kHz the sound is computed at (a 96 or 192 kHz device costs no more) |
| Audio callback load | over 100 %, the audio drops samples |
| Physics cores | the processors the physics thread may use (*held to N of M* on a hybrid processor), and whether Windows' power throttling is off for it |
| Runtime overruns | physics frames that finished after their deadline |
| Audio late / pending | sound events that arrived late, or were dropped from a full queue |
| Load protection | *ACTIVE* when the physics falls behind: it then updates the intake wall heat less often to catch up (never during a dyno run or a pause) |
| Dropped firings, pressure samples, exhaust acoustic | real-time transport losses, each counted apart |

![The Diagnostics tab (the rows above are further down the list)](guide/tab-diagnostics.png)

On a slow computer, in order:

1. Close other heavy programs; on a laptop, plug it in and pick the
   high-performance power mode.
2. View settings: *Exhaust waves: Standard*, a frame-rate cap of 30 or 60,
   or the *2-D cutaway*.
3. Rev lower: physics time grows with cylinders and engine speed. On the
   reference PC (i5-10600, 6 cores) a 12-cylinder sport car is at the limit
   and a W16 at half of it.
4. Check the exhaust for a very short part (under about 50 mm): it sets the
   time step of the whole exhaust.
5. A time scale of 0.5× (key `2`) makes a heavy engine audible again,
   slowed down, sound included.

Nothing a user builds is capped to fit one PC: the New engine window warns,
it does not refuse.

## Troubleshooting

| Symptom | Cause and fix |
|---|---|
| Silent or dull engine, late controls | The physics is too slow, not the audio: read *Physics real-time* in the status bar and the Diagnostics tab; see [Performance](#performance-and-the-real-time-factor). |
| No sound at all, real-time factor 1.00 | Is the engine running (RUN lamp)? Volume (`Z` + wheel, Audio tab) at zero? *Audio device / synthesis* reads 0 when no audio device opened: check Windows' default output device, then restart EngineLab. |
| The starter turns but the engine does not catch | The ignition is off (IGN lamp): press `A` once, then hold `S` longer. |
| Keys do nothing | The keyboard is in a tool window or a text field: click the 3-D view. When the main window loses the keyboard, the throttle, brake and starter are released. |
| An engine is missing from the menu | It is under **Not loaded**: pick it for the reason, fix the file, then **Reload engine** (`Enter`). |
| A command is greyed out or *Change rejected* | A dyno run is going: `D` cancels it. |
| *<file>: loaded, not as written* | The file holds settings this version does not read; see [Files](#save-load-and-share-engines). |
| *Unsupported engine file schema* | The file comes from a newer EngineLab: update. |
| *Impulse response not loaded* | A path's IR file is missing or unreadable; the path stays in free field, nothing else is substituted. |
| No pops on overrun | Afterfire is off on every engine until switched on in the Audio workshop; a cold exhaust cannot light it (Diagnostics, *Afterfire*). |
| The dyno stops with *brake could not hold* | The brake could not hold the engine at that point; try the other mode (`6`) or a hold (`H`) to see where. |
| The 3-D view is black or missing | The GPU has no OpenGL 3.2: the view falls back on the 2-D cutaway (view settings, *Renderer*). |
| *The simulation stopped* | The engine is stopped and silent; save your edits, then restart EngineLab. |
| EngineLab closed by itself | The next start names the incident file, in `%APPDATA%\EngineLab\logs` (paste it in the Explorer's address bar). Attach it and `enginelab.log` to your report; both stay on your computer until you send them. |
| SmartScreen blocks the program | The executable is not code-signed: *More info > Run anyway*. |

## What this guide does not cover

The physics and sound models ([simulation model](simulation-model.md),
[thermoacoustic architecture](thermoacoustic-architecture.md)), the voicing
files ([audio voicing](audio-voicing.md)), the measurement harnesses
([tests and validation](tests-and-validation.md)) and building from source
(the [README](../README.md)).
