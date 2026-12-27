# Changelog

All notable changes to EngineLab are listed here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and versions follow
[Semantic Versioning](https://semver.org/) (pre-1.0: minor versions may break
file formats, always with an in-memory migration).

## [Unreleased]

## [0.18.0] — 2026-12-27

### Added

- **Shadows in the 3-D view** (view settings, *Shadows*; off by default). The
  graphics card's time per frame goes from 1.6 to 3.1 ms on the K20A and from
  4.9 to 8.3 ms on the LS3 at 6,600 rpm (GTX 1660 SUPER, 1600 x 900).
- **The turbo is connected.** The 3-D view draws the charge pipe from the
  compressor to the intake, through an intercooler when the engine has one.
  These pipes are a drawing: the simulator holds the charge as one volume.
- **Launch control without a clutch pedal**: on a dual clutch, an automated
  manual or a wet-clutch CVT, hold the brake and the throttle, then let the
  brake go. These gearboxes used to load the engine far below its launch speed.
- **Two types of launch control** (*Equipment* and the ECU tuner's *Limits*,
  `limits.launch_type`): *Cut*, the limiter's hard stammer as before and still
  the default, or *Retard*, a deep growl: lit late, with some firings left to
  burn in the exhaust, which spins a turbo up before the car leaves.

### Changed

- **A dual clutch's upshift growls like a real one** (the "DSG fart"): every
  other firing goes unlit, in turn, and its fuel burns in the exhaust, as
  measured on two Golf R and an S3; the others are lit up to 40° after top
  dead centre. It used to cut three injections in four, an uneven stammer, and
  the engine now falls to the new gear in one go. An engine already saved
  keeps its own figures: for the new shift, set *Upshift retard* to 40° and
  *Upshift torque cut* to 0 % in its gearbox. The torque cut is no longer
  offered on the others. *Hand-over* sets how long it lasts, and a gearbox
  made a dual clutch starts at 110 ms, as a stock Golf R's.
- **The engine looks cast, not cut out of boxes** (*Solid* view): rounded
  blocks, heads and covers, ribs, cooling fins on the air-cooled engines,
  bolted timing covers and sumps.
- **The intake**: moulded plenums and airboxes of the same volume, with a lid,
  clips and ribs; a pod filter is pleated.
- **The exhaust**: flanges at the ports, welds at the joints, sleeves into the
  collectors. A silencer, a resonator and a catalyst no longer look the same.

### Fixed

- The 13B's ducts no longer float beside its housings: its ports go through
  them. With the microphone on the camera its sound follows its openings,
  0.2-0.3 dB quieter in the 3/4 view. The outlines no longer break into bright dashes, and the intake
  tubes' edges no longer show a sawtooth.

## [0.17.0] — 2026-12-26

### Added

- **Three settings for the pops and bangs**, in the Audio workshop's physics
  group and in the engine file: *Pops per second*
  (`exhaust_afterfire.overrun_firing_rate_hz`), *Overrun air*
  (`overrun_air_charge`: more air, louder pops) and *Pop burn time*
  (`burn_duration_s`: shorter is sharper). All are off in an engine that does
  not set them; the workshop's backfires switch installs 12, 0.25 and 3 ms.
- **ECU tuner: one number into many cells.** Select a block of a map and type:
  Enter sets every selected cell, as one undo step. Dragging the mouse selects
  a block, and a click on a cell selects its number, so typing replaces it.
- **The ECU tuner in the main window.** The status bar's right end, the Tune
  menu or `Ctrl+T` choose between the engine alone, the tuner under the engine
  and the tuner alone; *Detach* moves it to its own window and *Dock* back.
  Docked, a selected cell takes the digits and the arrows and the letters
  still drive the engine; Escape or a click on the engine gives them back. The
  window opens on the engine alone, as before, until you choose otherwise.
- **A clearer ECU tuner.** Tabs by theme (spark, mixture, boost, limits, VTEC,
  anti-lag, pops) replace the list, and it opens on the spark map. The map's
  3-D surface stands beside its table with the same selection: click it to
  select a cell, drag to turn it. The load rows an engine never reaches are
  folded away, a button shows them. A line over the map says what the ECU
  applies there and why it differs from the map: the engine's knock limit,
  knock control, a hot coolant, a gear change, nitrous, anti-lag, a fuel cut.
- **ECU tuning on the dyno.** While the dyno holds a speed (`H`), the ECU
  tables can be edited and the tuner says what each edit did to the torque,
  and all of them together. Such a run is marked *tuning* among the saved
  runs and in its CSV. A sweep still locks the tables.
- **A scooter's CVT is no longer a car's.** Its engine speed comes from its
  rollers' mass and its rear spring, both adjustable, as is the speed its
  clutch bites at. By default it revs higher foot-light than it did. A car's
  CVT has the speeds it holds foot-light and flat out.
- **The throttle's opening time**, beside its closing time: in *Design >
  Equipment > THROTTLES* and on the throttle body. 0.1 s both ways unless set.
- **The starter's speed**, on the crankshaft.
- **The first start says how to start an engine.** Until one has run on this
  computer, the engine view shows the three steps, with your own keys.
- **Help in the program**: the ⋯ menu has the user guide, the folder of your
  own files, and About (version, licence and notices).
- **A log and incident reports** in `%APPDATA%\EngineLab\logs`: after a
  crash, the next start says which file to attach to a report. They stay on
  your computer, and your user folder's name is left out.
- **Each type of gearbox has its own drawing** in the 3-D view, moving with the
  engine: a manual's collars, forks and lever; the selector drum and dogs of a
  sequential or motorcycle box; a dual clutch's two shafts and two clutches,
  the next gear already locked; an automated manual's hydraulic cylinders; a
  CVT's cone pulleys and steel belt; a scooter's rollers, rubber belt, spring
  and centrifugal clutch. The belts run at the radii of the live ratio.
- **A Gearbox view** beside *Exhaust* looks at it from behind the engine.

### Changed

- **The backfires were remade.** On most engines they gave a harsh click at
  full scale or nothing at all. The ECU now meters the overrun's fuel for the
  air the engine really draws, the charges burn one by one instead of in a
  steady flame, and each is heard over the length of pipe it fills. The
  result is separate, irregular pops with the body of recorded ones, on the
  overrun and on the wet rev limiter alike. Switching
  the backfires on replaces the former profile; your own settings are kept.
  Engines with the backfires off run and sound exactly as before.
- **The flat-six has a silencer, and the CP3 and CP4 a packed one.** The first
  had none, the other two an empty can, so all three were sharper than their
  family, and the flat-six clipped near its redline. They sound rounder above
  1 kHz, backfires on or off. Power is within 1 % on the flat-six and 0.2 %
  above 7,000 rpm on the other two (3 % at most below). An engine you saved
  from one of them keeps its own exhaust.
- **The ECU tuner's operating point** is where the ECU reads the map on a
  diesel and on a two-stroke too: it used to follow the manifold pressure,
  which is not their load, and marked the wrong cell.
- **A held speed on the dyno** lasts until you end it: it stopped by itself
  after 60 s.
- **The throttle stays where you set it** (slider or preset button) when you
  click in another window: it used to shut, so an engine could not be held
  under load while its ECU maps were edited. A throttle held by a key still
  shuts. The clutch and nitrous keys (`Shift`, `Y`, `=`) now act only while the
  main window is the active one: `Shift` in the ECU tuner no longer declutches.

### Fixed

- **Editing a part no longer throws the view away.** A change that restarts the
  engine (a valve's diameter, for one) keeps the camera, the drawn engine and
  the selected part.
- **A big engine says it is being drawn**, with its name and the time so far,
  instead of an empty view.
- **The limits of the part editors are wide open**: bore and stroke to a metre,
  inertia to 20,000 kg.m2, carburettor jets, runners, plenums, throttles, cams,
  clutch, turbine and exhaust sizes far past any engine built.
- **Each gearbox shows only its own settings.** A manual one no longer has an
  ignition cut.
- **A turbocharger needs a collector of its own.** Several could be fitted on
  an exhaust with one place; the others had no turbine. The inspector and the
  designer now say how many fit, and the designer gives a straight engine's
  parallel turbos a collector each. A sequential pair still shares one. Engine
  files that already have more load as before.
- **The starter key does nothing to a running engine.** It opened the cold
  start's air.
- The starter motor's hum is gone.
- Spark plugs grow with a bore past 117 mm, and the rings on some exhaust
  pipes are gone (they marked a pipe drawn shorter than it is; its inspector
  says so).
- **The program starts from a folder with any name.** From a folder with an
  accent it could miss its engines, and from one named in Greek, Cyrillic or
  Polish it did not start at all on a French or English Windows. Engines,
  parts, impulse responses, voicings and the accuracy sheet are now found
  whatever the folder is called.
- **Unsaved edits are no longer lost to a crash or a key press.** *Reload
  engine* (Enter) asks before it drops edits that are not saved. While an
  engine has some, EngineLab keeps a copy of them every 30 seconds and offers
  to restore them at the next start if it did not quit normally.
- **An error in the simulation no longer closes the program.** The engine
  stops, the sound stops, and your edits can still be saved.
- **A graphics card that cannot draw the 3-D view shows the 2-D cutaway**
  with the reason, instead of a black view.
- **A computer without a graphics driver no longer closes the program at
  start** (a virtual machine, some remote sessions): it shows the 2-D cutaway
  and says what is missing.
- **Each cylinder shows its own exhaust temperature**, not the engine's
  average, and the mean-work torque is right on two-strokes and rotaries.
- **The exhaust designer splits an engine into as many paths as it has
  cylinders**; it stopped at eight.
- **Interpolate in the ECU maps follows the axis values**, not the cell
  numbers, so unevenly spaced speeds fill in a straight line.
- With the tyre grip limit on, a two-wheel-drive vehicle brakes on both axles.
  Only the driven axle braked: a front-driven car needed 60 m to stop from
  100 km/h where it now takes 41. *Vehicle… > Driven axle braking* sets the
  split; left at 0 it follows the weight. Nothing changes with the limit off.
- **Settings this version does not know survive a save.** An engine file from
  a newer EngineLab lost them as soon as it was saved here. They are still
  named at the load and change nothing in the engine, but go back where they
  stood, in JSON and in YAML.
- **The rev limiter cuts every cylinder alike.** Just under the limit it cut
  sparks by a fixed clock, and an engine turning in step with it lost the same
  cylinders over and over: the flat-6 cut one 598 times in 10 s and another 37.
  The flat-6 and the Audi I5 sound different at the limiter, and turn 1.5 and
  3.3 % faster there. An engine revved with no load can now bounce on it.
- **A damaged impulse response no longer freezes the program.** A sound file
  whose header claims thousands of channels was read for ever; it is refused.
- **The rev limiter holds in a high gear.** Pulling a car, some engines still
  gained speed on it, hit the hard cut, fell back and began again. The soft
  cut now deepens when it does not hold; revved in neutral, the limiter is as
  it was.

## [0.16.0] — 2026-12-21

### Added

- **A datalog viewer** (Test > Open a datalog): opens a CSV the datalogger
  (key 9) wrote and plots the chosen channels against time, one lane each.
  The wheel zooms about the mouse, a drag pans, a double click or Fit shows
  the whole log, and the cursor reads every plotted channel and the active
  limits. *Last log* opens the one just recorded. Read-only, on its own
  thread: an hour-long log opens without stopping the interface, and the
  engine and its sound are untouched. A damaged row is skipped and counted.
- **A throttle closing time, per engine, off by default.** The THROTTLES
  inspector (Design > Equipment) gains *Closing*: *Closes as it opens* (the
  0.1 s lag every engine has had), *Own closing lag* (a time constant in
  seconds) or *Instant*; `intake.throttle_closing_time_constant_s` in the
  engine file and in scripts. A faster plate cuts the fuel sooner on a lift,
  so a turbo engine let go from full boost overshoots less. Engines without
  it run and sound exactly as before.

- **A fine outlet mesh, per engine, off by default.** The exhaust designer's
  *Fine outlet mesh* switch (`solver.exhaust_outlet_refinement_mm` in the
  engine file and in scripts) cuts the last 0.3 m before each outlet into
  the exhaust's finest cells, so outside air no longer leaks back to the
  valves through one coarse cell at idle. The time step is unchanged; the
  work grows with the cells (a 125 cc single keeps 1.5x real time instead of
  2.2x on the reference PC) and the sound moves a little. Engines without it
  run and sound exactly as before.


- **The turbine inlet's temperature is shown.** Anti-lag's exhaust limit
  reads a probe at the turbine inlet, but the app showed only the
  cylinders' mean (*Exhaust gas*), about 500 C while the turbine inlet is
  past 1,000 C. A turbocharged engine's *Exhaust gas* readout now has the
  turbine inlet as its second line (amber while anti-lag is held off by
  it), the turbo's inspector lists it, the drive log gains a
  `turbine_inlet_c` column before `limits`, and the Equipment window's
  anti-lag line gives it with its limit, working or let go. The engine runs
  as before.
- **Sequential twin turbochargers, as an option.** Two turbochargers can
  run one after the other (`sequential` in the engine file, "Sequential" in
  the turbo inspector, "2, sequential" in New engine): turbo 1 alone at low
  speed, where all the exhaust drives it and the boost comes sooner; above
  the switch speed, on boost, the ECU opens turbo 2's exhaust valve, then
  its charge valve once its compressor holds the charge's pressure, and
  both run. The switch dips the boost and torque for a moment, as on the
  real systems; an optional pre-spool valve lets a little gas through turbo
  2 before it opens and makes the dip smaller. It switches back a set speed
  lower (hysteresis), so it does not hunt. Off by default; every existing
  engine runs exactly as before.
- **The ECU tuner edits a map as a calibration tool does.** The keyboard
  moves through the cells (arrows, Shift to select a block, Tab, Page Up /
  Page Down to step, Ctrl+Z / Ctrl+Y); Ctrl+C / Ctrl+V copy and paste a
  block to and from a spreadsheet (a French one's semicolons and decimal
  commas included). A number beside the tool row sets the selection to it,
  adds it or scales by it in percent. A map exports to CSV and reads a CSV
  of the same size back, breakpoints and values. A double-click on a speed
  or load breakpoint moves it, the cells re-interpolated so the engine runs
  as before at every breakpoint (or kept, with *Axes: keep values*). The
  operating point is traced on the map where the ECU reads it, with its
  last moves; *Compare* tints each cell by its difference from the original
  or from another calibration file; *View* shows the map as curves (one
  line a load against speed) or as a 3-D surface. Every edit goes live
  through the same store as a typed cell, one undo step each; nothing
  changes until a map is edited.
- **An accuracy sheet: how close each catalogue engine is to its maker.**
  *Test > Accuracy sheet…* lists every catalogue engine's simulated peak
  power and peak torque, with their speeds, beside its maker's rated
  figures, the gap in %, the figure held at the maker's own speed, and the
  source. Accepted exceptions (the 13B's power, a road two-stroke at the
  production mesh) are marked as such; an engine with no sourced figure says
  "no maker figure". The running engine is highlighted. The figures come
  from a deterministic dyno run done once (`scripts/accuracy-sheet.ps1`,
  `assets/accuracy-sheet.csv`): opening the sheet runs nothing.
- **Why this sound (Listen menu).** A read-only window says, for the
  running engine, what shapes its sound: the firing order and intervals
  (even or not, and how often the pattern repeats), which cylinders meet in
  each exhaust collector and how far apart their pulses arrive, the lengths
  from port to collector and to the outlet, the mufflers, X- and H-pipes,
  turbos and intake, and the live speed, load, limiter, fuel cut and
  afterfire. Everything comes from the engine's geometry and the published
  telemetry; pipe resonances and muffler losses are textbook estimates and
  say so. Metric units only. Physics and sound unchanged.
- **A listening room of your own, off by default.** More (⋯) > *Listening
  room* > *Load impulse response…* convolves the sound with your own room's
  impulse response (a WAV, AIFF or FLAC file; EngineLab ships none), as the
  last stage before the output limiter, with a 25-100 % wet mix. The
  response is normalised to unit energy so the level holds, and cut at 3 s
  (you are told) so the sound stays in real time; changing the
  file while the engine plays crossfades without a click. A file that is not
  a usable response is refused with its reason. The choice is saved and
  restored at start-up. Off, the sound is unchanged bit for bit. A pass-by
  recording keeps what you hear, room included; the offline audio export and
  the loop packs are rendered without it.
- **Turbochargers of different sizes on one engine.** With two or more
  turbochargers, the turbo inspector sets each unit's size against the
  others (`unit_sizes` in the engine file): a smaller unit has less flow
  and smaller wheels, spins faster and spools sooner. All sizes 1 (the
  default) run as before.
- **A radial turbine's flow, as an option.** `turbine_nozzle_and_rotor`
  (the turbo inspector's "Radial turbine flow") passes the turbine's gas
  through a nozzle ring and a rotor in series (Watson & Janota): the same
  flow once choked, up to 12 % less at low pressure ratios. Off by default.
- **A two-stroke's port corners, in the app and in scripts.** The exhaust
  and transfer ports' inspector has a "Corner radius" (and lists it when
  set), and engine scripts take `two_stroke.exhaust_port_corner_radius_mm`
  and `two_stroke.transfer_port_corner_radius_mm`. A rounded corner opens
  the port more slowly than a square one; it was only in engine files and
  in New engine. A plain port becomes one window to take it; left at 0,
  nothing changes.
- **Boost creep is named.** A wastegate too small for its exhaust flow lets
  the boost run past its target while wide open (a 900 mm2 gate held 4.5
  for a 3.0 target on a heavily boosted six). The engine panel's limits
  read "boost creep" and the status bar says to give the wastegate more flow
  area.
- **A twin-turbo V can have an H- or an X-pipe.** New engine's "H-pipe" and
  "X-pipe" exhausts, and the exhaust designer's + H-PIPE / + X-PIPE, now
  take a turbocharged V: each bank keeps its own turbine on its collector,
  and the balance pipe or X goes after the turbines, in the downpipes. Both
  used to refuse it. Engines without one run exactly as before.
- **Features off by default, in one window.** *⋯ > Features off by default…*
  lists, read-only, the 28 features a new engine has off (individual
  throttles, VTEC, the cam phaser, compressor surge, radial turbine flow,
  the intercooler, nitrous, the active exhaust valve, the engine brake,
  afterfire, the wet limiter, cycle variation, tyre grip, the automatic
  gearbox, six two-stroke options, launch control, the overboost cut,
  anti-lag, and five settings of the app), each with what it does, where it
  is turned on and its measured cost, dated from the journal. A test fails
  when an engine file gains an off-by-default switch the list does not
  name.


- **Limits on the pops and bangs, in the ECU tuner.** With backfires on
  (Audio workshop), the *Pops and bangs* page sets how long the overrun
  pops last on one lift, how long they take to thin out after that, the
  speed above which and the coolant temperature under which they do not
  run (`afterfire.*` in the ECU tables). All 0, the default: the pops run
  as before. Without backfires they do nothing.
- **Turbochargers of different sizes on one engine.** With two or more
  turbochargers, the turbo inspector sets each unit's size against the
  others (`unit_sizes` in the engine file): a smaller unit has less flow
  and smaller wheels, spins faster and spools sooner. All sizes 1 (the
  default) run as before.
- **A radial turbine's flow, as an option.** `turbine_nozzle_and_rotor`
  (the turbo inspector's "Radial turbine flow") passes the turbine's gas
  through a nozzle ring and a rotor in series (Watson & Janota): the same
  flow once choked, up to 12 % less at low pressure ratios. Off by default.
- **Boost creep is named.** A wastegate too small for its exhaust flow lets
  the boost run past its target while wide open (a 900 mm2 gate held 4.5
  for a 3.0 target on a heavily boosted six). The engine panel's limits
  read "boost creep" and the status bar says to give the wastegate more flow
  area.

### Changed

- **A rotary is counted in rotors.** The engine plate read the 13B as
  "Inline-6 · 3 928 cm³ · 121.2 × 56.7 mm", its six faces as cylinders; it
  now reads "Rotary, 2 rotors · 1 309 cm³", the displacement the New engine
  window gives. The cycle strip under the 3-D view names a rotary's rows
  R1 F1 to R2 F3, rotor and face, as the exhaust designer does, instead of
  C1 to C6. A user guide (`docs/user-guide.md`) covers the application end
  to end.

- **Choosing another engine no longer freezes the window while its 3-D
  view is drawn.** The view is built in the background, as an edit's
  already was: the window answers at once, the view reads "building the 3-D
  view…" and the engine appears when it is ready. Building it is also faster
  (a designed X16 2.4 → 1.1 s, a V8 0.43 → 0.29 s), with the same drawing.
- **An engine file from another version loads as written, says what it did
  not read, or says why it cannot load.** Engine files are now schema 10
  and name the EngineLab version that wrote them. A file holding settings
  this version does not read (a newer version's, or a misspelt key) still
  loads, and a notice lists them: their values are not in the engine, and a
  save drops them. The same notice follows an *Apply* in the JSON engine
  editor, and the startup report lists a saved engine's unread settings. A
  file from a newer schema is refused with a message naming both versions.
  Every older file (schemas 1 to 9) loads exactly as before. 0.15.1 and
  earlier refuse a schema 10 file ("Unsupported schema version") instead of
  loading it without the settings added since schema 9 began, about 120 of
  them (two-stroke ports and reeds, carburettors, nitrous, engine brake,
  exhaust valve, rotary, gearbox styles...). Values clamped into range on an
  import are now shown too; they were only listed for saved engines.

- **The exhaust port is drawn at its size, and keeps it.** The 3-D view drew
  every four-stroke's exhaust port at a third of the bore, whatever was set,
  so a new port diameter moved nothing on screen; it now draws the port the
  engine flows (a production port looks as before). The diameter set in the
  app is kept in millimetres (`exhaust_port_diameter_mm` on the camshaft): a
  new exhaust valve diameter no longer drags the port with it.

- **The exhaust port's diameter is the whole port, the size of its pipe.**
  The editor showed it per valve while the 3-D view drew all the valves in
  one hole, so a 36 mm primary sat on a port that read 25 mm. It now reads
  and sets the whole port (both valves of a four-valve head together), with
  the per-valve figure beside it; the engine flows the same. A rotary's
  exhaust port is set the same way, and drawn at its size instead of a
  third of the face. A two-stroke's exhaust port opens its window's editor
  (width, timing, power valve) and is drawn as the round hole of its
  window's full area. A primary now flares from its port's bore to its own
  instead of meeting it in a step.

- **Individual throttles are as wide as their runners.** The designer and
  the throttle layout choice shared the single body's area out between the
  runners, so a sport four's plates were narrower than their runners (a
  K20A's 31.9 mm in 40.4 mm runners): a restriction at full throttle, and a
  step drawn in each runner. A plate in a runner now takes the runner's bore
  where it sits, and the 3-D view lines each body up on its runner. Bodies
  ahead of the plenum keep the total area, as before. Only new designs and a
  new throttle layout choice change: saved engines keep their plates. A
  designed K20A gains up to 9 % at the top; a designed LS3 with individual
  throttles loses up to 16 %, the share its narrow plates had been adding by
  amplifying the runner's ram wave (135 kPa in the port, without boost).

- **The status bar shows only what lasts, the worst first.** It lit on most
  engines that ran well: an engine at its rev limiter read as over-revving
  (twelve of the eighteen catalogue engines cut above their redline), and a
  tip-in's lean cycle or one rich frame showed as a fault. Over-revving is
  now measured against the limiter, 2 % past it as the engine's damage is; a
  reading shows once it has held a second and goes a second after it ends,
  except one that damages the engine now, which shows at once; grip at its
  limit is information, not a fault. The firing-pressure fault gives its
  numbers, the pressure and the engine's limit.

- **No more freeze on a live edit.** Every edit taken by the running engine
  rebuilt the 3-D scene on the interface's thread (up to 0.4 s, twice for an
  edit touching two groups), and the view stood still meanwhile. It is now
  built beside it, and the view draws the old scene until the new one is
  ready.

- **The flame feels residual gas as published (issue #9).** A charge
  diluted by what stayed in the cylinder burns slower by Poulos and
  Heywood's law, felt by the turbulent front as Hires, Tabaczynski and
  Novak derive it; a throttle no longer slows the flame on top of that.
  Every maker's full-load point still passes; idles change (their sound
  too), and four catalogue engines get more idle air to keep theirs:
  flat-6, 2JZ, Hayabusa, CP4.

- **Four-stroke petrol engines burn and lose heat as measured.** A
  four-stroke piston engine now burns 97 % of the fuel its oxygen allows
  (NACA Report 616), in place of an unsourced 82-93 % that fell at low
  piston speed, and its walls take Woschni's combustion term, as the
  diesel's already did. The two were hiding each other: unburnt fuel
  masked a cylinder that converted what it burnt too well. At lambda 1
  a K20A's best brake efficiency is now 0.39, under the 0.40 measured on
  a modern 13:1 engine (EPA's A25A benchmark). Full-load torque moves
  by a few percent (more at 2,000 rpm), idles within 20 rpm, the sound
  within a dB but the five-cylinder's (louder). Two-strokes and the
  rotary keep their previous combustion.

### Removed

- **The "Over 3 s / Next cycle" button** of the bore, stroke, connecting rod,
  valve and camshaft edits. The two could not be told apart by ear, and a
  valve or mass edit restarts the engine anyway; the pause seen with both
  was the interface rebuilding its 3-D scene (see Changed). Every such edit
  now reaches the running engine at its next cycle.

- **A turbocharger's wheel no longer bursts.** Past its top speed line a
  wheel was damaged until it burst, and the engine then ran without boost
  until it was stopped: a line set by mistake (a design speed of 300 krpm
  with the line on it) stopped a turbo dead under load, with no clue why.
  The line stays where a compressor map ends (1.3 times the design shaft
  speed), and past it the wheel still loses its efficiency, which keeps the
  shaft from running away. The turbo's "Top speed line" setting is gone; a
  file's `maximum_shaft_speed_rpm` is ignored.

### Fixed

- **Three or four valves a side, no diameter written.** Each valve kept a
  two-valve side's diameter, so the side's head area grew 1.5 or 2 times.
  Beyond two a side the valves now share that area out (0.327 of the bore
  for three intakes, as on production five-valve heads), and the designer
  lifts them as their diameter. Engines with one or two valves a side, every
  catalogue engine among them, are unchanged.
- **The 3-D view draws the valves the engine runs.** A fourth valve a side
  was not drawn, and the view used its own, smaller, default diameters. It
  now draws up to four a side at the simulator's diameters; three or four
  stand on an arc inside the bore, their stems leaning to the camshaft.
- **Screen fixes from a tour of every window.** VTEC's "Engages at" read
  5,799 rpm for 5,800 and stepped to 5,849; it now steps on whole 50 rpm.
  The exhaust designer's flow view no longer stacks a V8's eight primaries
  on top of each other, and at 1,280 x 720 its property fields no longer
  run under the packing buttons. A rotary's exhaust paths and telemetry
  layout row count its rotors (the 13B read "6 cyl."). The Fuel window
  shows its whole note, the pass-by start marker reads "Start -500 m" in
  full, the new engine table's bore / stroke row shows the bore and stroke
  given, and a carburetted engine's telemetry lists no injectors. Figures
  meant without decimals lose them ("758.333 rpm" in the ECU tuner), the
  Equipment window writes °C, the "VTEC" heading keeps its capitals, and
  every tool window is titled "EngineLab - ...".
- **The 3-D view no longer draws twin exhaust pipes in one place.** A
  designed inline engine with two pipes or an X-pipe drew both pipes and
  both silencers on top of each other, a motorcycle V4's X-pipe did the
  same, and the Hayabusa-like 4-2-1 ran one secondary through the other
  into its merge. They now stand side by side. Drawing only: the sound and
  the simulation are unchanged.
- **Each exhaust tip flames with its own afterfire.** The 3-D view lit
  every outlet's flame with the whole engine's afterfire, so a pop in one
  bank of a dual exhaust lit both tips, and each of the Merlin's twelve
  stacks flamed whenever any cylinder popped. Each flame now shows the
  afterfire of the gas that leaves by its outlet: a separate bank, or two
  banks joined by an H-pipe, flames at its own tip; an X-pipe or one muffler
  with two tips shares its flame between them. A single outlet looks as
  before; the sound and the engine do not change.
- **A turbocharged engine file with an H or an X between its banks drives
  each bank's turbine.** The simulator put one turbine on the H's far side,
  so the other bank's pipe bypassed it and a second turbocharger never
  turned (a designed twin-turbo V8 held 1.16 at full load, 1.96 now); with
  an X it applied the turbine at the tailpipes instead.
- **An engine script's port timing and width work on a two-stroke with
  port windows.** Over a base engine whose ports are windows, the script
  wrote a scalar the windows masked and the engine was refused; the
  windows now move and scale with the group, as in the app's port editor.

- **A two-stroke with transfer ducts of its own sounds and reads all of
  them.** The intake sound and the intake runner's pressure took the
  first duct's port alone; they now weigh every duct by its open area.
  Engines without ducts (every built-in one) are unchanged.
- **An engine file that names the `direct_injection` part injects on the
  intake stroke.** The part injected late in compression, so its
  injectors could deliver only a sixth of the cycle: a turbocharged
  five-cylinder ran lean and misfired at full load from 4,500 rpm. It now
  uses the engine designer's window. Designed engines are unchanged.
- **An audio export and a loop pack follow the ECU's idle target and rev
  limiter.** They idled at the engine's configured idle and ran the limiter
  stage to 3 % over the redline whatever was tuned in the ECU page. A tuned
  idle target or limiter is now what they run to. An engine left untuned
  exports exactly as before.

- **The built-in engines idle at their target.** Their idle air was the
  same 12 mm2 whatever their size: the 5.0 L V8 idled at 473 rpm for 720.
  They now take 12 mm2 a litre, as the engine designer sizes it.

- **Anti-lag stops at its maximum time.** The time limit restarted
  whenever another exit condition held the system for a frame, so a
  0.5 s limit could run a full second and let the turbine inlet pass
  1,050 C. It now counts the whole lift.

## [0.15.1] — 2026-11-27

### Added

- **The exhaust port's diameter, in the app.** Clicking a four-stroke's
  exhaust ports in the 3-D view offers the port's diameter: the round hole
  that flows what each port flows at full lift, per valve, every cylinder's
  (until now the file's `exhaust_port_head_area_fraction` only). A
  production port is about 0.71 of the valve; a ported head reaches
  0.80-0.90. The running engine takes it. Engines are unchanged until it is
  set.

### Fixed

- **An H-pipe or X-pipe can be taken off.** Once fitted with + H-PIPE or
  + X-PIPE it could only be undone before the exhaust designer forgot its
  history. The new **- H/X** button (and Delete, or the part's right-click
  menu) takes any H or X off, the designer's and a file's too: the pipes it
  cut run whole again, and a dual exhaust it had made one path is two paths
  again, as it was.
- **The interface fits a small or scaled screen** (issue #10). At 150-200 %
  Windows scaling, or on a 1366 x 768 laptop, the windows were larger than
  the screen and cut off. Where the screen cannot hold the largest window's
  minimum, the whole interface is now shrunk to fit, and every window opens
  inside the screen. A screen with room for it is unchanged.
- **A rare hang of the simulation threads** (issue #8, reported with its
  fix by alxndrustinov). A worker could go to sleep just as a new step was
  published and never be woken, leaving the engine frozen at full CPU. Seen
  on ARM; on x86-64 the processor already prevented it, and nothing in the
  physics or the sound changes.

## [0.15.0] — 2026-11-26

### Added

- **More of an engine set in the app, no JSON needed.** In the 3-D view's
  inspector: the crankshaft takes the redline, a V's bank angle and each
  cylinder's top dead centre (the crank pins and firing order follow); the
  spark plugs their count per cylinder and the rev limiter's cut; the rods
  the rod and piston masses; each valve side its count and diameter; the
  turbo its rotor inertia and design shaft speed; the gearbox the automatic
  driver's shift points; the airbox its volume and the inlet duct its length
  and bore; the heads each bank's own cam centrelines; the camshaft a cam
  phaser (fitted at no advance, then set at idle, midrange and redline).
  Equipment fits, sets and removes an engine brake on a four-stroke.
- **Throttle bodies on the plenum**: a third throttle layout, one body per
  cylinder on the plenum's mouth (Equipment and New engine), the one a
  V4 superbike's airbox has. Switching to individual throttles and back now
  returns to it instead of to a single body.

- **Simulation accuracy profiles for the measuring tools.**
  `DynoSweepHarness`, `RealtimeBudgetHarness` and `PressureProbeHarness`
  take `--accuracy realtime|balanced|engineering|high-precision`: one ladder
  that divides the exhaust and intake meshes, their couplings and the crank
  step by 1, 2, 4 or 8, and says on stderr what actually ran. `realtime` is
  the application, bit for bit; the finer ones run slower than real time.
  The exhaust mesh can now go down to 10 mm (it stopped at 25 mm). New
  single knobs: `--taper-refine` (finer cones only), `--min-duct-cells`,
  `--mass-ledger` (the exhaust network's mass balance per point). A
  `--crank-degrees` finer than the solver allows is now refused with a
  message instead of exiting silently.
- **Two-stroke reed petals (optional).** An engine file can describe its
  reed's petals (`two_stroke.reed`: count, free length, width, thickness,
  material modulus and density, damping ratio, stop-plate lift, window,
  discharge coefficient). The reed then lifts, rings and closes late as a
  cantilever does, and lets gas back out of the crankcase while it is open.
  Without petals the reed is the perfect check valve it always was, and
  every engine, catalogue and saved, behaves exactly as before.
- **Two-stroke inlet tract (optional).** With reed petals, an engine file
  can describe the tract from the reed to the bellmouth
  (`two_stroke.inlet_tract`: length, diameter, slide position). Its gas then
  moves and rings as a pipe does (a quarter wave at c/4L), and the reed sees
  that wave instead of a carburettor stuck to it. It costs real time: an
  RD350 with one runs about 1.1 x real time at 8,000 rpm. Without a tract
  nothing changes.
- **Two-stroke port windows (optional).** An engine file can list its
  exhaust and transfer ports window by window (`exhaust_windows`,
  `transfer_windows`): each its own opening angle, width, rounded corners,
  discharge coefficient, and if you have measured one, a discharge map
  against how far it is open and the pressure across it. A boost port that
  opens a few degrees later, or rounded corners, now change the engine. No
  measured map ships with EngineLab. Without windows, nothing changes.
- **Two-stroke transfer ducts (optional).** With windows, an engine file
  can also give each transfer its own duct from the crankcase
  (`transfer_ducts`: length and area at each end), and each transfer window
  says which duct feeds it. A boost port's short duct and the main ports'
  long ones are then separate pipes with their own waves. Without ducts,
  nothing changes.
- **New engine offers the two-stroke options.** A designed two-stroke's
  table now lists port corner radius, transfer ducts, reed petals and, with
  petals, an inlet tract, each off at zero. Reed petals ask for their
  damping and discharge coefficient by hand: no measured default exists.
  Editing a port's timing or width on the engine moves or scales its
  windows, and fitting a power valve marks them.
- A two-stroke's transfer ports, clicked on the engine, offer the ports'
  discharge coefficient, the crankcase compression ratio and the scavenging
  loop (until now in the file only), and say when a port width is derived
  from the bore. The exhaust port shows the real-time exhaust mesh and how
  many of its cells the narrowest pipe holds: the real-time mesh reads a
  two-stroke's power low, most on a narrow tail.

### Changed

- The airbox snorkel's rule in New engine says what it is: it shapes the
  intake's sound only. The "Fine" exhaust waves option says it applies to
  four-strokes only.

### Fixed

- **The pass-by's exhaust points backward.** The trackside microphone heard
  the tailpipe as the engine's own microphone does, from behind on the
  pipe's axis, whether the car was coming or going. Above the pipe's ka = 1
  (1.3 kHz on an 82 mm pipe) the exhaust now beams back along the lane: a
  coming car is duller, and it opens up once past (9.8 dB at 6 kHz, 20 m
  either side, on an 82 mm pipe).
- **No notch in a dual exhaust's pass-by.** The trackside microphone summed
  the engine microphone's two channels, which heard two outlets 0.9 m apart
  at different distances: a deep notch at 4.4 kHz on the LS3 and the flat-6
  (7.8 kHz on the Big Twin). Both channels are heard from one point while it
  listens.
- The idle could not be set on an engine whose ECU tables were saved before
  the idle target existed: the missing target is now added from the
  engine's defaults.
- **Two-stroke scavenging kept oxygen the cylinder could not hold.** The
  exhaust port was offered the residual's composition at a fixed
  nitrogen ratio, so the fresh air's nitrogen left with the burned gas and
  the trapped charge kept extra oxygen; and that biased gas was offered at
  the cylinder's own energy density, about 40 K colder than the cylinder.
  The cylinder's contents at transfer opening are now tracked as their own
  zone and leave at the cylinder's pressure and temperature. Two-strokes
  make 3-7 % less peak power (the RD350-like twin 34.7 -> 32.9 kW); every
  four-stroke is unchanged, bit for bit.
- Tools: `DynoSweepHarness --advance-offset` now shifts a saved engine's
  own spark table with `--saved-ecu`; `PhysicsPerfHarness --trace` starts
  an engine as the dyno sweep does and refuses to dump a point the engine
  did not reach, and marks the rows its intake network was flushed on;
  `PressureProbeHarness` takes `--saved-engine file [--saved-ecu]`.
- Tools: `PhysicsPerfHarness --trace`, `--freerev` and `--overrun` without
  `--filter` traced the built-in default twin whatever `--catalog-root`
  held; they now refuse to run without an engine named, and print the
  engine they trace.
- A two-stroke cylinder whose original gas was all scavenged out could
  read its exhaust port's composition as NaN (a residual zone drawn to a
  subnormal mass). Guarded; the RD350-like twin is unchanged bit for bit.

## [0.14.1] — 2026-11-23

The first published release of 0.14: the v0.14.0 tag did not compile on
Linux (a GCC missing-field-initializers warning in the top bar, an error
there) and was never released, so 0.14.1 carries everything listed under
0.14.0 below; nothing else changed.

## [0.14.0] — 2026-11-23

### Changed

- **A new interface, "Test cell".** The application now looks like an
  engine test cell's desk rather than a generic dashboard: graphite
  chrome, nearly monochrome, with colour kept for data (amber for gas
  above ambient and boost, violet below, cyan for the intake charge, red
  for heat, knock and faults) and for lit lamps; condensed Barlow for
  text and IBM Plex Mono for figures (both embedded); 2 px corners and
  hairlines instead of rounded cards; sentence case everywhere.
- **The top bar** holds the engine plate (the picker, an amber lamp when
  the engine is edited and unsaved), four menus and a row of state lamps
  (IGN, CRANK, RUN, DYNO, BOOST, LIMIT, KNOCK, FAULT, LOG, B, PAUSE).
  *Design*: new engine, exhaust designer, equipment, vehicle, save, save
  as, delete, import, export, edit JSON, reload. *Tune*: ECU tuner, fuel,
  A/B. *Test*: dyno run, dyno CSV, datalog. *Listen*: audio workshop,
  pass-by. `⋯`: key bindings, units, full screen. `Ctrl+M` opens the
  menus and the arrows walk between them; every command and key
  stays reachable.
- **The control desk**: an ignition switch and a momentary starter, a
  vertical throttle fader with its scale, speed and throttle in large
  figures, the drive controls in pairs.
- **The cluster**: a segmented tachometer with its shift band and
  redline, and six live channels with a trace of their last seconds.
- **The engine view**: a neutral studio light and grey metal, so the
  gas colours read; the cycle panel and pressure legend no longer cover
  the speed controls on a small window. The 2-D cutaway takes the same
  colours and stays as light to draw.
- Every secondary window (ECU tuner, exhaust designer, audio workshop,
  engine designer, fuel, equipment, pass-by, vehicle) takes the same
  colours, corners and labels.
- The simulation and the sound are untouched (the deterministic
  harnesses are bit-identical before and after).

## [0.13.0] — 2026-11-22

### Added

- **The 3-D view shows what the engine's controls and cycle are doing.**
  Camshafts turn at half the crank's speed under their timing chain,
  advanced by the variable cam timing, with VTEC's lock pin sliding in on
  the high cam; throttle plates (each runner's on individual throttles) and
  a slide carburettor's slide follow the throttle; an active exhaust
  valve's butterfly opens and shuts; a turbocharger's wastegate flap and
  blow-off valve lift; a fitted nitrous kit is drawn with its bottle, line
  and plate, spraying while it flows. Under the strobe only (so nothing
  flickers at full speed), each spark plug sparks at the ECU's advance and
  each injector's spray shows while it is open. Every element follows a
  value the simulation already computes; the simulation and the sound are
  untouched. Throttle bodies, carburettors (float bowl, slide tower, bell
  mouth), the exhaust valve's housing and actuator and the wastegate's
  canister are drawn as the parts they are; a four-stroke radial shows
  its cam ring, pushrods and rockers; two-strokes show their spark plugs;
  cam and timing covers keep the shafts hidden in the solid view. A
  carburettor's slide shuts its whole bore and its needle stays in its jet
  over the whole lift; the wastegate's actuator is a short arm on the
  turbine's outlet and a rod along the shaft.
- **Save the 3-D view as a PNG** (settings menu, *Capture*). The info line
  under the view now also shows how long the renderer takes per frame.

### Fixed

- **Carburettors no longer drawn inside one another in the 3-D view.** A
  V two-stroke whose cylinders stand side by side along the crank (a V4
  with shared pins) put its carburettors in one another in the valley; they
  now stand in a row along the crank. A radial with several intake paths
  drew all their plenum drums and throttles in one place.

## [0.12.0] — 2026-11-22

### Added

- **V engines with an odd cylinder count** (V3, V5, V7...) in New engine.
  The longer bank carries the extra cylinder and the shorter bank's
  cylinders stand centred between it, one crank pin each; they fire evenly
  (a V3 four-stroke every 240 deg, a V5 every 144 deg). A Dual exhaust on a
  V5 is a 3-into-1 on one side and a 2-into-1 on the other.
- **One throttle for the engine, or one per cylinder.** New engine has a
  Throttles choice (Automatic, One for the engine, One per cylinder) and the
  Equipment window a THROTTLES section that refits an engine either way, the
  plates' total area kept and a carburettor resized. One per cylinder puts a
  plate in each runner (individual throttle bodies), drawn there in the 3-D
  view. A four-stroke spark engine's only; off by default.

### Changed

- **Faster simulation, two-strokes most of all.** A multi-cylinder
  two-stroke's cylinders, crankcases and intake paths now run on the worker
  threads, and the simulation threads keep one logical processor per core.
  Real-time factor on the reference PC: the V4 two-stroke 0.89 -> 1.43 (it
  now runs in real time), I3 two-stroke 0.92 -> 1.27, RD350 1.27 -> 1.59;
  four-strokes gain 5-10 % (LS3 1.32 -> 1.43, 2JZ 1.30 -> 1.39). The
  physics and the sound are bit for bit unchanged.

### Fixed

- **A radial two-stroke** drew all its carburettors as one, on the crank's
  axis: each is now at its own cylinder. New engine also refuses a radial
  two-stroke: its cylinders share one crankcase, where the pistons sweep a
  nearly constant volume, so it cannot scavenge.
- **Individual throttles lost 10-11 % of their full-load torque** against a
  single throttle body: a wide-open plate damped the intake's ram wave. Wide
  open it is now the runner itself; engines without them are unchanged.

## [0.11.1] — 2026-11-19

The first published release of 0.11: the v0.11.0 tag did not compile on
Linux (a GCC shadow warning in the pressure probe harness, an error there)
and was never released, so 0.11.1 carries everything listed under 0.11.0
below; nothing else changed.

## [0.11.0] — 2026-11-19

### Added

- **H-pipe and X-pipe in one click.** The exhaust designer has **+ H-PIPE**
  and **+ X-PIPE** on its flow view: one click joins the banks' two pipes a
  third of the way from the collectors, with a 250 mm balance pipe or a
  compact X of the pipes' bore, built exactly as the New engine window's.
  A dual exhaust drawn as two paths (the flat-6, the Merlin, a designed
  "Dual" V8) becomes one path first, both exhausts kept. Before, an H had to
  be drawn part by part and could not be drawn correctly at all (the
  connections never made the balance pipe a side branch), and two paths
  could not be joined without losing one exhaust. The new part is selected
  to edit its sizes; Undo takes it off. Engines without one are unchanged.

### Fixed

- **No more pipes through the engine in the 3-D view.** On X, W and other
  large layouts the exhaust primaries could run through the block and the
  collector sit inside the gearbox (an X12's 12-into-1). Pipes now go round
  the engine and its gearbox; a collector that has no room where it was
  moves to free space its primaries reach, and a pipe too short to go round
  is drawn longer (shown as stretched in the inspector) instead of through
  the engine. A V's Y behind the engine, a turbo, carburettors and intake
  boxes follow the same rule. X and W intakes with ports on opposite sides
  are drawn with two plenum boxes joined by a balance tube. Only the
  drawing changes: the simulation and the sound are untouched. A very large
  engine may take a little longer to redraw after an edit (an X12 2.0 ->
  2.9 s).
- **Cleaner exhaust tubing in the 3-D view.** Each pipe now starts from a
  shape bent as a tube bender would (straights and smooth arcs), the
  clearest of several, so fewer pipes cross, kink or knot near their ports
  and collectors; a collector turns to face primaries that arrive from
  behind it. The collector also moves with the primaries' length -- further
  back, or hanging below the engine -- so long primaries no longer fold into
  hairpins and short ones no longer curl. On every engine, catalogue
  included, only the drawing changes.

### Changed

- **The New engine window builds an H-pipe or an X-pipe on a one-bank
  engine** (an inline, a single rotor bank, turbocharged or not): its
  collector is split into two pipes, then joined. It was refused ("this
  engine has one bank"). Two banks on a turbocharged engine are still
  refused, as before: the simulator bolts a turbine to each collector.

- **Silenced exhausts no longer hiss over the engine.** The silencer flow
  noise added in 0.10.0 buried the note of engines with a silencer (the 2JZ
  most clearly) under a broadband rush: 8-37 dB more at 8 kHz and up to
  40 dB at 63 Hz, while the overall level hardly moved. It is now off by
  default; engines without a silencer are unchanged, bit for bit. The
  tailpipe jet's own noise stays as in 0.10.0.
- **A fuller exhaust low end.** Below 200 Hz the sound at each tailpipe now
  follows the gas simulation's own flow out of the pipe, which the acoustic
  network under-rendered on hard-working engines (a two-stroke expansion
  chamber measured 5-6 dB closer to its published recording at 63-200 Hz).
  The exhaust gains about 1.5-3.5 dB at 125-250 Hz; the deepest sub-bass
  (under 31 Hz) is slightly lower. Chosen by listening.

## [0.10.0] — 2026-11-17

### Added

- **A turbocharger's top speed line.** Past it (1.3 times the design speed
  by default, editable in the turbo's inspector as "Top speed line") the
  compressor's efficiency collapses, so the shaft can no longer run away;
  a wheel held past it is damaged and finally bursts, and the engine then
  runs without boost until it is reset. The inspector shows the damage. No
  catalogue turbocharger comes near it (1.07 at most).
- **An overboost cut** in the ECU (`limits.overboost_kpa`, in the tuner,
  off by default): set to a margin such as 40 kPa, the fuel is cut while
  the boost runs that far past its target, and comes back at half of it.
- **The Fuel window shows the energy per kilogram of oxygen** (about 13 MJ
  for every real fuel), marked when it is past 14.
- **Exhaust designer: a cylinder can feed any part.** The cylinders are
  listed in From after the components, and on the flow view a cylinder or a
  part is dragged onto another part to connect them. Right-click a part to
  replace it with another type (its connections, bore and length kept) or
  delete it; right-click a cylinder to disconnect it.
- **Exhaust designer: undo and redo** (UNDO, REDO, Ctrl+Z, Ctrl+Y) over the
  last 100 edits of the working copy.
- **- PATH asks how the cylinders join**: a Y junction keeping both
  collectors (the pipe after them gives the legs their length), or one
  N-into-1 rebuilt with a primary like the destination's for every cylinder.
- **VTEC, fitted, tuned and switched from EngineLab.** The ECU tuner has a
  VTEC ON / OFF switch and four settings (on, engagement speed, hysteresis,
  minimum throttle) on an engine with VTEC cams; on any other four-stroke or
  rotary, FIT VTEC CAMS (or "VTEC cams" on a valve in the 3-D view) fits
  them, their duration and lift editable there, and "No VTEC cams" takes
  them off. All of it while the engine runs, no file to edit and no new
  engine; the switch always lands on a base circle. A VTEC light beside the
  tachometer shows when the high cam runs, and the side panel on how many
  cylinders. Engines without VTEC cams are unchanged.
- **One engine file, its ECU maps inside.** A saved or exported engine is a
  single file (JSON or YAML) that carries its tables, so a copy opens
  anywhere with its maps. Saves from 0.9.1 and earlier, with their tables
  in a `.ecu.json` beside them, still load, and the next save puts the
  tables inside.
- **Drag and drop.** Drop an engine file (`.json`, `.yaml`), an engine
  script (`.els`) or ECU maps alone (`.ecu.json`) on the window to open
  it. EngineLab asks first when the running engine or its maps have edits
  not saved that the file would replace.
- **A loop pack for games** (Audio workshop, LOOP PACK FOR GAMES...): from
  the idle to just under the redline, every 250, 500 or 1,000 rpm, each
  point held on the dyno at full throttle and motored with the throttle
  shut, then recorded once settled. Each loop spans whole engine cycles and
  runs seamlessly from its end into its start, in an engine and an exhaust
  layer (BeamNG's `soundConfig` and `soundConfigExhaust`), with one gain
  for the whole pack: 48 kHz mono WAV, an optional OGG copy, and
  `loop-pack.json` with each loop's measured speed and the cylinder count
  to declare. Also `EngineLabOfflineAudioExporter --loop-pack`.

- **An active exhaust valve.** In the exhaust designer, right-click a
  silencer (or any part with one part before and one after) and pick
  **Bypass it with an active valve**: a pipe beside it, ending in a tailpipe
  of its own, opens behind a valve; the 3-D view draws the split and both
  tailpipes. Any pipe fed by another part can take one (**Active valve at
  its inlet**). A two-stroke is not offered one: its exhaust is its
  expansion chamber (the nitrous kit stays).
  Drive gets a switch and a key (`-`): automatic opens it above an engine
  speed or a throttle (3,500 rpm or 50 % by default, set in **Valve actuator
  settings...**), shut and open hold it. It takes 0.3 s to move, does not
  click, and fully open it is exactly the same exhaust without the valve.
  Nothing changes on an engine without one.

- **A pass-by run.** The top bar's **Pass-by** window: the car waits at a
  standstill a chosen distance before a trackside microphone (500 m by
  default), a scripted driver takes the pedals and the gears and drives a
  program past it to a chosen distance beyond (500 m): a standing start at
  full throttle (on launch control when the tables carry it), a constant
  speed then full throttle from a point before the microphone, a constant
  speed, or full throttle lifted at the microphone; through the gears or up
  to one gear and held there. Past the end it lifts, brakes and the sound
  fades out. A strip seen from above shows where the car is, its speed, its
  gear and the time; **Record WAV** saves the run as heard to
  Documents/EngineLab recordings. Stop gives the pedals back.
- **A trackside microphone.** The pass-by run's, and in the 3-D view's
  settings, *Sound*, *Trackside microphone*, where the car loops past at its
  own speed. It stands 7.5 m beside the lane, 1.2 m up (both settable in the
  Pass-by window) and hears the car with its delay (a car 500 m away is
  heard 1.5 s late), the Doppler shift, the intake and engine first and the
  exhaust as the back of the car goes by, the air's absorption of the treble
  (ISO 9613-1: at 500 m the air takes 11 dB at 4 kHz), and the ground's
  reflection: asphalt, gravel, grass, snow or none (grass, 500 m away, takes
  30 dB at 500 Hz). Its level is the real one (6 dB less each time the
  distance doubles) or, *Normalised*, the far car's timbre as loud as at the
  closest approach. Off at every start; nothing changes while it is off.

- **Anti-lag.** A turbocharged petrol engine's ECU tables carry it, off;
  the Equipment window, the tuner or its Drive switch arms it. With the foot
  off it holds the throttle open, fires late, runs its own mixture and cuts
  sparks with their fuel kept, every cylinder in turn; the cut charges burn
  in the hot manifold, before the turbine, so the boost stays up and the
  turbo keeps spinning (2JZ: 1.4 bar and 95 % of its speed after 2 s off the
  throttle, with no exhaust limit). How many
  sparks it cuts, and only then how far it closes the throttle, keeps a
  chosen share of the engine braking (*Engine braking kept*, 50 %;
  *Aggressiveness* caps the opening): it never makes the engine gain
  speed. *Rally* works on every lift; *Launch* only
  while launch control holds the car on the line, to build boost before the
  start. It lets go in neutral or with the clutch out, over its maximum
  speed, after its maximum time (the throttle re-arms it), over its exhaust
  temperature limit at the turbine inlet (1,050 C, a turbine's rating: the
  2JZ reaches it about a second into a lift and comes back 50 C lower) and
  at the limiter; letting go with the foot off, it cuts the fuel at once, so
  the boosted manifold gives no surge. The Equipment window says why it
  waits. Off, nothing changes.

- **An Equipment window** (top bar, *Equipment*): every optional part in
  one place, each fitted in one click, all its settings on one page and a
  live line saying what it is doing or what it waits for: the nitrous kit
  ("Armed, waiting for 95 % throttle, over 3000 rpm"), the active exhaust
  valve (*Fit a bypass valve* puts it around the silencer nearest the
  tailpipe; its mode and actuator settings; how far open it is; not on a
  two-stroke), VTEC (fit
  the cams, the switch and its settings; which cylinders run the high cam)
  and launch control. The Drive panel scrolls when the window is shorter
  than it, so a fitted option's switch is never cut off.

- **A nitrous kit.** The Equipment window's *Nitrous* section shows only
  *Fit a kit...* until one is fitted; then its shot, bottle, bottle
  temperature, heater, throttle and speed window, progressive ramp, spark
  retard and mixture, wet or dry, an unlimited bottle if wanted, a push
  button if wanted, and a refill. Drive shows *Nitrous* to arm it: armed, it
  sprays at full throttle in its speed window, and with the push button on
  only while `=` is held. The nitrous
  is real oxygen in the charge: knock, cylinder pressure and breakage still
  apply, a lean kit runs lean, and the bottle cools and loses pressure as it
  empties without its heater. Saved with the engine; nothing changes on an
  engine without a kit.
- `EngineLabPressureProbeHarness`: a pressure transducer in an exhaust (the
  cycle and its harmonics in dB SPL at one place of a component, and what the
  outlets' flow radiates at a distance), and
  `EngineLabOfflineAudioExporter --exhaust-cell-mm` for a render on a
  measurement mesh. `tests/reference-data/winterbone-acme/` is the ACME
  diesel single with the three silencers measured in Winterbone & Pearson.

### Changed

- **An open tailpipe no longer swallows the wave it reflects.** The outlet
  scaled the reflected pressure by (1-M)/(1+M) of its exit flow; measured
  open pipes with flow (Davies 1980, Peters 1993, Allam & Abom 2006)
  reflect it whole at low frequency. The sound is slightly fuller: +0.2 to
  +0.7 dB on the catalogue, more on an open straight pipe (the BSA A50
  reference, +1 to +5 dB per octave, closer to its measurement).
- **Boosted engines make more of their power.** The generated spark map took
  5 degrees off for every bar of boost on top of the knock model and its
  control, which already retard a charge that knocks, so a turbo engine ran
  late twice over. The map now holds its full-load advance under boost: the
  2JZ gains 3.3-3.5 % with no knock, the Merlin 1.1-2.6 %; the EJ25 and
  the I5 are held by their knock limit and do not move. The 2JZ's and the
  Merlin's full-load sound moves with them. A saved ECU keeps its map.
- **The target AFR map goes to 30 (lambda 2.04)**, from 18 (lambda 1.22).
  Tables saved before keep their values and take the new limit when they
  load. The combustion misfires lean of lambda 1.60 and loses most cycles
  by 1.73, as published lean-limit measurements do (it started at 1.12,
  which left a lean-burn build without power).
- **An automated manual gearbox shifts like one.** On an upshift it cuts the
  spark and the fuel first and opens its clutch only once the engine has
  stopped driving (at most 0.15 s later), so the engine no longer flares
  into the limiter between gears (a K20A flared 220-310 rpm and hit it on
  every shift; now 33 rpm at most).
- **An automatic gearbox changes down when you ask for power or brake**,
  not only when the engine lugs: pressing the pedal raises the speed it
  shifts at, and braking changes down early to hold the engine in its band.
- **The number of gears is typed in**, with no cap (the inspector's
  *Forward gears*); the ratios are spread between first and top as before.
- **The 3-D view's combustion chamber follows the compression ratio** at
  real scale: the head stands above the piston at top dead centre by the
  clearance volume's height, so raising the ratio lowers the head.
- **The I5's and the TDI's exhaust collectors face their primaries**: a
  collector with ports beyond its mouth turns to take them straight across
  (a turbo collector sends its gas on into the turbine), instead of the far
  primaries turning back and looping through the others.
- **The ECU tuner shows a group of single settings as one page**: the
  anti-lag's six settings, VTEC's four and the limits (rev limit, launch
  control, overboost) are each one entry of the selector, one row per
  setting, instead of one entry holding a single number each.
- **Message boxes and dialogs open inside their window** when they fit
  there whole and do not cover the 3-D view, so a screen recorder capturing
  one EngineLab window films them too (the tool windows' confirmations, the
  exhaust valve dialog). Menus and lists stay windows of their own, and so
  do the boxes over the 3-D view: inside the window they were cut short or
  hidden under the 3-D view. To film those, capture the screen. The file
  pickers stay the system's own.
- **A silenced exhaust hisses with its flow.** Each silencer now radiates
  the broadband noise its gas flow makes through it, rising steeply with
  speed (Green and Smith's measurements), and the tailpipe jet's noise is
  computed against the outside air instead of the hot gas, without the
  former x100 fudge. Silenced engines sound brighter at high load (an
  I5's brightness 0.09 -> 0.16), open stacks lose some jet hiss.
- **A turbo's whine grows with the shaft speed** faster than its air power,
  as measured compressor noise does.

### Fixed

- **Save no longer writes over the next saved engine.** Saving a saved
  engine a second time (Ctrl+S) renamed the running engine to the next one
  in the My engines list and wrote over that one's file, then the next one
  at the next save: an Audi RC8 saved three times overwrote "Diesel V Six
  Truck", "Diesel V8 Truck" and "Eight-Rotor". Their earlier contents are
  not recoverable from the files.
- **A turbo fitted to the running engine brings its ECU settings.** The
  engine kept the tables it had without one, so the Equipment window and
  Drive offered no anti-lag (a flat-6 3.6 turbocharged in the inspector),
  and the tuner had no boost target or overboost cut. They now come with
  the turbo (anti-lag off, as on any turbo engine), and anti-lag goes when
  the turbo or petrol does.
- **An exhaust cone no longer makes sound out of nothing.** In the audio
  exhaust a tapered pipe (a megaphone, a two-stroke's expansion chamber, the
  Merlin's stacks) passed its pressure wave unchanged from its narrow end to
  its wide one, so the wave came out with more power than it went in with:
  the ACME single read 6-9 dB over its published measurement, and now reads
  within 1.3 dB. The Merlin is about 6 dB quieter; the RD350 is 5-6 dB
  quieter at idle and low speed and 1-2 dB louder at the top. Engines
  without a cone sound exactly as before.
- **A combustion flame no longer slows itself down.** Its speed was diluted
  by its own burned gas as it spread; it now burns into the charge as it was
  at the spark. Full-load torque is up 0.5-2.9 %.

- **A stalled engine is no longer destroyed standing still.** Stopped at
  full load past its firing-pressure limit (a dyno brake that stalls it),
  it kept counting its last cycle's peak as damage and broke within
  seconds at 0 rpm.
- **The part inspector scrolls when it is taller than the view.** A gearbox
  of many gears (16, say) hung its last ratios, its Reset and its style
  button below the window, out of reach; the panel now stops above the
  playback row and scrolls with the wheel.
- **3-D view: no connecting rod passes through the crankshaft.** The main
  journals are drawn only between the throws; across a throw there is only
  its pin, where the big end swings.
- **3-D view: a V's banks stand as their rods put them.** Rods side by side
  on a shared pin set the banks one rod width apart; rods on pins of their
  own, a throw's width; fork-and-blade or articulated rods line the banks
  up. A designed V8 with shared pins stood a whole throw apart.
- **3-D view: a two-stroke's power-valve housing sits on its barrel**, just
  above the exhaust port, instead of floating over the pipe.
- **3-D view: a V4 two-stroke's expansion chambers no longer run through
  each other** (nor the RD350's two): chambers side by side are spaced by
  their bellies' width, both sides moving outwards alike.
- **Tooltips show in the tool windows** (ECU, Exhaust designer, Audio,
  Fuel, Vehicle, New engine): only the main window had a tooltip window, and
  it shows none over another window.
- **A YAML export keeps the ECU maps and the engine's voice.** It used to
  write the engine alone, without the voicing it names, so tuned tables were
  lost on the way and an imported copy spoke with the default voice.
- **ECU maps saved before a setting existed load with its default** in the
  tuner's LOAD and its file watcher, as a saved engine's always did.

- **Removing an exhaust path no longer wires its cylinders anyhow.** Each
  cylinder used to get a default primary and a new merge spliced after the
  same pipe: a V8's dual 4-into-1 merged into one side became a chain of
  five merges and lost the removed side's collector. A cylinder moved
  between paths now joins its neighbours' collector with a primary like
  theirs (a 4-into-1 becomes a 5-into-1).
- **The exhaust designer no longer rounds a part's values when you only
  select it.** Selecting another part re-read the shown values, so a
  763.27 mm pipe became 763.3 mm; an untouched field now keeps its value.

- **The boost no longer runs away when the stoichiometric ratio is
  lowered.** The Fuel window kept the heating value when the ratio
  changed, so a lower ratio burnt more energy in each kilogram of air
  (petrol's heat at methanol's ratio: 2.2 times), and nothing bounded the
  turbocharger's speed: a 2JZ on such a fuel reached ten bar. The heating
  value now follows the ratio unless you set it yourself (one you set is
  kept, however far from a real fuel), and the top speed line holds the
  shaft.

The audit of 2026-11-16 (`docs/audit.md`, lots 0-8):

- **Crashes**: a deeply nested expression in an engine script, ECU tables
  in a YAML alias loop, a click on a gearbox's last ratio after the gear
  count shrank, and a live gearbox edit racing the simulation no longer
  crash the app. A malformed knock-limit curve is refused instead of
  producing NaN spark advance.
- **A new design can no longer overwrite another saved engine** whose name
  maps to the same file; a name that is a Windows device (CON, NUL...), too
  long, or read back as an ECU file is refused when saving, not after.
- **Exports**: the Audio workshop's render and loop pack use the running
  engine with its tuned ECU, not the catalogue engine; a failed or
  cancelled overwrite leaves the old render whole; a diagnostic pressure
  tap no longer overwrites a file with overwrite off.
- **Logs and pass-by recordings** started within the same second get
  their own files, and a log keeps one time base.
- **Accented folder names** work in script includes and the ECU file
  watcher.
- **The exhaust designer** opened before Save As keeps the new name;
  removing a path keeps each remaining path on its own turbo; its "solver
  cost" note compares with the engine before the apply.
- **Escape in a Vehicle field** restores the running value; **Build** in
  the New engine window takes the last value typed; the Audio workshop's
  physics fields follow a newly loaded engine; an ECU reset clears the
  anti-lag's timeout.
- **Driving**: engine braking through the gearbox loses power to it instead
  of creating some (a K20A's downshift peaks at 7,541 rpm, not 7,753);
  aerodynamic drag uses the atmosphere's air density (1.196 kg/m3 at the
  default 22 degC, not a fixed 1.225); a live atmosphere edit reaches the
  clutch's cooling.
- **Fuel and ECU**: a wet nitrous kit's fuel counts in the fuel used; the
  overboost cut also cuts the fuel of the overrun pops.
- **Files and scripts**: a YAML engine with an out-of-range value is
  repaired as a JSON one is; a JSON whole-number field refuses a fraction or
  an oversized value instead of truncating or wrapping it; a script's
  listening distance in metres is read as metres.
- **Exhaust**: a live remesh of a tapered pipe keeps its gas; opening a
  scalar exhaust in the designer keeps every route's length (a cylinder's own
  primary, the collector trunk, the straight body, the tailpipe).
- **Sound**: a paused turbocharger rings down instead of holding its
  whistle; a tapered intake runner no longer amplifies its own wave (only
  the EA288 tapers in the catalogue, under 2 dB in one band); the exhaust's
  fast and slow parts are added at the same instant, so they no longer
  partly cancel around their crossover (the timbre moves by a few dB in
  some bands, the overall level within half a decibel). A closing
  valve and the exhaust boundary's history were also corrected, measured
  at no more than a fraction of a decibel on the catalogue.
- **Keyboard**: Ctrl+M opens the More menu and Ctrl+P the engine picker;
  the More menu lists every tool window (Exhaust designer, Fuel,
  Equipment, Pass-by, Vehicle, ECU tuner, Audio workshop, the datalog, the
  A/B switch). In the tool windows Tab reaches every button and choice,
  with a visible focus ring, and the arrow keys move a choice. A key
  binding that would also fire with Shift, or a save chord, is refused
  when the key map is read; the dyno-statistics key opens the Dyno tab.
- **Layouts at the smallest window**: the top bar hides its least-used
  buttons instead of drawing them on top of one another; the readouts
  shrink their figures instead of cutting them, and drop the coolant and
  exhaust-gas cells under 100 px; the ECU tuner's anti-lag page and maps
  stay above their buttons; the Pass-by window keeps its microphone level;
  a VTEC engine's telemetry tab makes room for its row; the small section
  headings are easier to read.
- **3-D view**: the paused stroboscope holds the turbo and gearbox shafts;
  a scalar exhaust's mid pipe shows its own gas, not the first primary's;
  a 0.1 gear is drawn as 0.1; an inspector with two choices no longer hides
  its note. Intake runners no longer bend tighter than a diameter (the
  plenum stands where they have room), a 4-2-1's secondaries no longer
  coil through each other as deeply, and a pipe drawn longer than the
  simulated one says so in its inspector (6 catalogue pipes, where the
  authored length cannot reach between the parts).
- **Release archive**: it carries the licence texts of nlohmann/json,
  yaml-cpp and JUCE, and its command-line tools read the catalogue shipped
  beside them instead of the build machine's.

## [0.9.1] — 2026-11-10

The first published release of 0.9: the v0.9.0 tag did not compile on Linux
(three GCC warnings, errors there) and was never released, so 0.9.1 carries
everything listed under 0.9.0 below; nothing else changed.

## [0.9.0] — 2026-11-10

### Added

- **The DSG fart.** On a loaded upshift a dual-clutch gearbox no longer
  only retards the spark: the ECU also cuts the injection on part of the
  firings, spread over the cylinders in firing order, as a production
  engine does. Those cycles misfire, and the exhaust note breaks up for the
  tenth of a second the shift lasts. The share of firings cut is
  `dual_clutch_upshift_cylinder_cut` in the engine file (0.76 by default,
  0 for the retard alone). No catalogue engine uses a dual clutch, so the
  catalogue's sound is unchanged.
- **Trucks and their engine brake.** The designer's "Built for" list has a
  Truck: a heavy-duty engine (11.5 m/s at the governor, idle 600, boost
  2.8) in a 40 t tractor with a 12-speed automated gearbox, geared to cruise
  85 km/h near 1,200 rpm. A truck's four-stroke gets a compression-release
  engine brake (a "jake brake"), the only use that does. Its switch appears
  under Cruise: a click lists its stages (a six: 2, 4 or 6 cylinders) and
  Off; key 0 steps through them. It holds in gear with your foot off the
  pedal and the clutch in, cuts those cylinders' fuel and opens one exhaust
  valve 2 mm at the top of their compression, so the air they compressed
  blows into the exhaust instead of pushing the piston back; the 3-D view
  shows that valve opening. It lets go below 1,000 rpm, in neutral (a blip
  at rest no longer ends in its bark) and during a shift. Its bark is the
  gas dynamics' own: no sound was added. A saved engine keeps it
  (`engine_brake` in the file). Flat out a truck changes up just past its
  peak power (1.05 x, the designer's `automatic_upshift_rpm`), not at
  1,600 rpm.
- **A Vehicle window.** The top bar's Vehicle button, beside Fuel, opens the vehicle: mass, drag, frontal
  area, tyre radius, rolling resistance, grip, axle load, wheelbase, centre
  of gravity, brake force, the driven axles and the tyre grip limit, each
  typed in and taken by the running engine, with the road load at the
  present speed.
- **The number of gears is a choice.** The gearbox inspector offers 1 to 16
  gears: first and top keep their ratios and the ones between are spread
  with an equal step; the engine restarts. A gear's ratio can now be set up
  to 25 : 1 (it stopped at 10, under a truck's first gear).
- **Automated manual gearbox.** A sixth gearbox style, one clutch the
  gearbox works itself (Selespeed, SMG, Easytronic, a truck's AMT): no
  pedal, it creeps and launches as a dual clutch does, but an upshift takes
  the engine's torque away, opens the clutch, and gives the torque back as
  the clutch locks in the new gear (the drive pauses; a foot left flat on
  the pedal no longer flares the engine onto its limiter), and a downshift
  is blipped. It starts an upshift early enough to open its clutch at the
  shift point. Pick it in the gearbox inspector ("Automated manual") or
  `shift_style: automated_manual`. The shift time is the gearbox's
  `shift_duration_s` (an estimate, not a unit's figure).
- **The injection and the intake are picked by clicking them.** On the 3-D
  view, the injector (or the throttle body) offers port injection, direct
  injection or a carburettor, and the airbox, the inlet duct or the
  throttle body offers an airbox, a pod filter or open trumpets. Each is
  fitted as the designer fits it, sized for the engine (injector flow,
  carburettor jets and venturi, airbox volume, bellmouths), and the engine
  restarts with it. A diesel stays direct-injected: its injector says so
  instead of offering a choice.

### Changed

- **A two-stroke's carburettor holds its mixture at part throttle.** The
  slide part-way open is now the carburettor's throat, and the needle
  follows it: a designed two-stroke no longer leans out and stalls at small
  openings (the 1, 10 and 20 % throttle buttons stalled a designed V4 and a
  250 single). Full throttle is unchanged; the needle clip richens or leans
  part throttle by about 8 % a notch. No catalogue engine has a two-stroke
  carburettor, so the catalogue is unchanged.
- **A new octane is taken at once.** Changing only the octane (Fuel window
  or the combustion chamber) no longer restarts the engine, pauses it, or
  measures the knock-limited spark again: the running engine's knock model
  reads the new octane at the next step, and no spark map or knock limit is
  touched. The advance is yours to tune in the ECU; the knock control still
  pulls back what the octane cannot take. The fuel keeps its name. Another
  fuel or another fuel value still restarts the engine.
- **An alcohol in the tank is metered right.** A fuel of another
  stoichiometric ratio (E85, methanol) now resizes the injectors and any
  carburettor jets for the same mixture, as a tuner does (methanol takes 2.3
  times the fuel mass), so they no longer run out at high rpm. The ECU's
  fuel learning took its sanity bounds in petrol AFR and threw away the
  rich cycles of an alcohol: the I5 on methanol ran lambda 0.74 for 0.84,
  the LS3 and the flat-6 rich at low rpm. Petrol engines are unchanged.
- **The ECU tuner shows the mixture in the fuel's own AFR** (13.2 on petrol
  reads 5.81 on methanol); the map is still stored in lambda. Its richest
  value goes from 10.5 to 9 petrol AFR (lambda 0.61, past the rich-misfire
  limit), for alcohol maps; the shipped maps are unchanged.

### Fixed

- **A turbo on a single is drawn, and it can be set.** On an engine whose
  exhaust has no collector (a single, a twin with two separate pipes) the
  turbo now sits at the end of the primary pipe, in the 3-D view and in the
  gas dynamics, instead of an invisible model at the tailpipe; click it to
  change its settings. Such a turbine takes every exhaust pulse whole, so
  a turbo fitted or designed on it now gets a wastegate twice as large;
  a single saved before with a turbo may overboost until its wastegate
  area is enlarged in the turbo's inspector. Catalogue turbo engines are
  unchanged.
- **A zero-length collector, splitter or outlet can be given a length by
  clicking it**, and back to 0. The length can now be set on every
  exhaust element from the 3-D view (0 or 10 mm to 30 m); an element under
  about 50 mm is warned as costly.
- **The injector can be clicked.** It sat inside the see-through intake
  runner, and the click always went to the runner's wall.

## [0.8.1] — 2026-11-06

The first published release of 0.8: the v0.8.0 tag's build failed a Linux
test and was never released, so 0.8.1 also carries everything listed under
0.8.0 below.

### Fixed

- **The cruise control no longer hunts.** On most engines it swung the
  throttle between 0 and 20 % every couple of seconds, the engine speed
  rising and falling around the set speed. It now settles and holds; set
  during a hard pull, it runs up to about 3 km/h past the set speed before
  settling.

## [0.8.0] — 2026-11-05

### Added

- **Fuels.** The top bar's *Fuel* button (beside *Exhaust* and *ECU*)
  opens the Fuel window; the combustion chamber in the 3-D view edits the
  same fuel. Pick a fuel from the list (95 and 98 RON, E10,
  E85, E100, methanol, avgas 100LL; EN 590 for a diesel) or edit its octane
  (cetane on a diesel), heating value, stoichiometric ratio, latent heat and
  laminar flame speed. The engine restarts on the new fuel. An engine whose
  map is held under a measured knock limit (a designed engine, the I5) has
  that limit measured again for the new octane, the engine paused for a few
  seconds meanwhile.
- **The ECU meters in lambda.** A spark engine's mixture map is petrol AFR
  (lambda x 14.7) and another fuel is metered at the same lambda, as a
  flex-fuel ECU does: a K20A on E85 holds lambda 0.90 and burns 1.49 times
  the fuel (without it, it would have run at lambda 1.45). The Air / fuel
  readout shows the lambda beside the AFR; the Telemetry tab names the fuel.
- **Bearing friction and cooling airflow** in the crankshaft's and the
  cylinder block's inspectors.

### Changed

- **The gas is thermally perfect.** Each species' heat capacity follows its
  temperature (JANAF), so a burnt charge expands at gamma ~1.27 instead of
  ~1.35: the old gas extracted ~13 % too much work. Every engine makes less
  power and runs hotter exhaust, and its sound changes: at the same steady
  point most engines move by less than 1 dB, the LS3 is 3.6 dB louder (its
  measured head), the EA288 2.3 dB (more fuel), and the K20A's pulses are
  sharper (crest 2.6 -> 3.5). With it:
  the LS3 and the 2JZ breathe through their measured heads and cams, a
  multi-valve head's tumble speeds its flame, and friction follows
  Patton-Nitschke-Heywood (the rpm-squared terms are gone). Every catalogue
  engine is within 15 % of its maker's rated torque and power, except the
  13B at 8,500 rpm (16.8 % under, a named exception).
- **The Big Twin's flame and the common-rail diesel's fuel limit.** The Big
  Twin's flame-speed calibration, fitted under the old gas, is fitted again
  (power -25.5 % -> -5.7 %); the diesel's full-load fuel limit at 4,000-4,500
  rpm leaves its smoke limit to bind at rated power (EA288 -19 % -> -12 %).
- **A coasting engine resumes its fuel earlier when it falls fast.** After a
  wide-open blip a heavy engine resumed its fuel at 1.5 x idle with a dry
  port and dipped toward a stall (the Merlin to 589 rpm). The resume now
  leads the fall by 0.45 s, at most 1.55 x idle.

- **An inspector choice opens a list.** The gearbox's shift style (and every
  other choice in a part's inspector) stepped to the next option on each
  click; the button now opens the list of options, the current one ticked.
- **A hand-edited engine file no longer vanishes from the menu.** A value
  outside its range (an octane of 150, say) is brought into it when a saved
  or catalogue engine is read, and the start-up report says what was
  changed. A file that still cannot be read is listed at the bottom of the
  engine menu, under *Not loaded*: picking it says why. A catalogue file
  that failed used to disappear without a word. *Reload engine* (Return)
  reads every engine file again.

### Fixed

- **A designed diesel keeps its fuel up to its peak power speed.** The
  designer stretched a car diesel's full-load fuel limit to the redline, so
  a slow engine rated near its top speed (a marine six at 750 rpm) lost a
  sixth of its torque there. The limit now follows *Peak power speed*; an
  engine whose peak power is left at its default is unchanged.

## [0.7.8] — 2026-11-01

### Fixed

- **Launch control arms in first gear.** It armed from second gear only: the
  ECU counted first as neutral. Standing in first at full throttle the engine
  now holds `limits.launch_rpm`.
- **A rotary's exhaust designer opens.** Clicking *Exhaust* on a rotary
  closed the application: the designer tried to draw a rotor's port passage,
  which it shows inside its rotor, as a node of its own.

### Changed

- A release no longer reruns the tests when CI already passed on the tagged
  commit (about an hour saved a release).

## [0.7.7] — 2026-10-31

### Added

- **A rotary can be sized by its rotor.** The engine designer shows the
  rotor's radius, eccentricity and width beside the displacement, as bore and
  stroke beside a piston engine's: give either. The displacement is the whole
  engine's as Mazda counts it (a 13B is 1.3 L), so 8 L on 4 rotors makes four
  rotors of 2 L.

### Fixed

- **A designed rotary has one exhaust per rotor.** With the automatic exhaust
  (the designer's default) each face had its own primary, three exhausts a
  rotor, in the simulation as well as on screen. A rotor's faces now open onto
  its one port, as on the catalogue's 13B. Designed rotaries saved before keep
  the exhaust they were saved with.
- **A rotary's exhaust is drawn from its ports.** The exhaust designer shows
  one source a rotor; in the 3-D view each rotor's pipe leaves from its port,
  where it ran through a junction beside the engine and looped back.
- **A rotary no longer crashes the application.** The cycle panel of the 3-D
  view counted a face's 1,080 deg in 180 deg strokes and read past its four
  stroke names; a face's strokes are now 270 deg each.
- **Launch control works.** The ECU was never told the gear or the road
  speed, so it never armed. Set `limits.launch_rpm` in the ECU, stand in gear
  and open the throttle past half: the engine holds that speed until the car
  passes 5 km/h.
- **Saving no longer writes over another engine.** After *Save engine as*, an
  edit from the 3-D view, the exhaust designer or the A/B switch gave the
  engine its old name back, and the next *Save* replaced the engine it was
  saved from. Edits no longer rename the engine (the JSON editor included:
  *Save engine as* names it). An imported file named like an engine of the
  menu now runs as "<name> (imported)".
- **An engine with an H-pipe loads again.** A saved or catalogue engine whose
  exhaust has a balance pipe was refused on load ("crossover port must be 0 or
  1") and dropped from *My engines*. Changing a merge or splitter's type in the
  exhaust designer keeps its balance pipe.
- **The H-pipe is drawn as an H.** In the exhaust designer the balance pipe
  stands between the two pipes it joins instead of pushing one side two
  columns back; in the 3-D view it leaves and meets each pipe across its
  flank, and the pipes keep their lanes (the right one ran down the middle).

## [0.7.6] — 2026-10-30

### Added

- **A rotary's intake ports can open in stages.** The switched cam profile
  (*Profile switch*, `switch_rpm`) now works on a rotary, as a Renesis opens
  its auxiliary ports near 6,300 rpm. It switched only on a piston engine
  before. The catalogue 13B is unchanged.

## [0.7.5] — 2026-10-30

### Fixed

- **A dyno start could still cancel itself on Linux.** 0.7.4 closed the
  race on Windows; one start in a few thousand still ended at once on Linux.

## [0.7.4] — 2026-10-30

### Changed

- **The intake can be turned up further.** Its level in the side panel, the
  Audio workshop and a voicing file now goes to 4 (about +13 dB over the
  default), where it stopped at 2: a stock airbox sits well under the
  exhaust, and listeners who want the induction roar can now hear it. The
  default mix is unchanged.

### Fixed

- **Starting the dyno could cancel the run at once.** About one start in
  a thousand ended immediately with no point, as if it had been stopped.

## [0.7.3] — 2026-10-30

### Changed

- **A diesel's premixed burn follows its ignition delay.** It was a fixed
  share of the fuel (8 % on the TDI); it is now the fuel that has mixed with
  the air by the time it autoignites, so a long delay (idle, a cold engine,
  low cetane) burns harder at first. The TDI's idle clatters 1-4 dB louder;
  full load barely moves (torque within 0.15 %). A file can keep the fixed
  share with `compression_ignition_mixed_premix: false`.

### Fixed

- **The dyno holds a light engine steady.** Its brake swung light shafts
  (Hayabusa, CP3, CP4, the 13B) by 15-61 rpm about a held point and could
  stall a CP2 it caught at low speed; every catalogue point now holds within
  9 rpm, and torque moves within 1.3 %.

## [0.7.2] — 2026-10-30

### Fixed

- **A very big designed turbo engine reaches its boost.** The designer gave
  every turbocharger a 130,000 rpm design speed, whatever its wheel: a
  162 mm marine wheel ran 1,100 m/s and never finished spooling (1.34 of
  3.0 bar on a 193 L six). The design speed now comes from the tip speed the
  boost needs, so the six reaches 2.96 bar in 3-4 s.
- **A designed diesel's injector is sized on its injection window**, not on
  the whole cycle as before: the marine six ran at lambda 3.0 and a quarter
  of its torque (10.7 kN.m, now 38.9 kN.m). The catalogue's diesels keep
  their own injectors.
- **The rev limiter's bands scale with a slow engine's limit.** On a 750 rpm
  limit the fixed 220 rpm band cut the fuel from 530 rpm. Engines limited
  above 2,450 rpm (the whole catalogue) are unchanged.
- **A big designed diesel gets a crank of its size** (inertia scaled by the
  cylinder's size), so it no longer hunts under the dyno's brake.
- The dyno instruments hold an engine whose idle is below 550 rpm: their
  starter released at 550 rpm whatever the engine.

### Changed

- **The intake's airbox and plenum are volumes with a length.** Above its
  first mode an airbox behaves as an expansion chamber, and it was modelled
  as a point volume that swallowed 16 to 35 dB of the intake between 1.6 and
  4.5 kHz. It now loses what a chamber of its size does (1 to 9 dB): the
  induction's upper notes come through an airbox. The master moves by under
  1 dB on most catalogue engines (the I5 and the TDI the most): with a stock
  airbox the intake stays well under the exhaust, as on a real car.

### Added

- `IntakeTransferHarness`: the intake's acoustic transfer, frequency by
  frequency, with and without its airbox and filter.
- `TurboDownstreamAuthorityHarness --spool <rpm>`: the turbo's spool second
  by second at a held speed.

## [0.7.1] — 2026-10-30

The application is 0.7.0's. The release builds of 0.6.0 and 0.7.0 failed one
test under GCC (the designer's size test: its dyno absorber swung the 25 cc
single, not the engine), so neither was published; 0.7.1 is their release.

### Fixed

- The designer's size test holds its engines with a stable absorber, and the
  CI names each failed test in a public annotation.

## [0.7.0] — 2026-10-30

### Added

- **Rotary (Wankel) engines.** `cycle: rotary` runs one to ten rotors, each
  with its generating radius, eccentricity and width. A rotor's three faces
  each run a 1,080-degree cycle of the eccentric shaft: the face's volume
  follows the rotor, its gas pushes the eccentric, its heat leaves through
  the long, thin chamber, and its side ports open and shut as the flank
  sweeps them. A rotor's faces share one intake runner and one exhaust port.
- **A 13B-class twin-rotor in the catalogue**
  (`engines/18_mazda_13b_renesis_like.engine.yaml`), after the RX-8's
  high-power Renesis. It makes 233 N.m at 5,500 rpm and 169 kW at 8,500,
  against Mazda's 211 N.m and 184 kW. Its port timings and sizes are
  estimates, not Mazda's drawings.
- **The engine designer designs rotaries.** *Rotary (Wankel)* takes a rotor
  count and Mazda's displacement (one face a rotor, 1.3 L for a 13B), and
  sizes the rotor, the ports, the two plugs a face, the ignition, the
  redline and the exhaust from it.
- **The 3-D view draws a rotary as one**: each rotor turns at a third of the
  shaft's speed on its eccentric, inside its epitrochoid housing, and each
  face's flame rides its flank. Clicking a rotor shows its size and its
  face's pressure.

## [0.6.0] — 2026-10-29

### Added

- **The exhaust is set in the engine designer, before the engine is built.**
  The designer has three pages: Engine, Intake & fuel, Exhaust. The Exhaust
  page chooses the system (the family's, single, dual, dual with an H-pipe or
  an X-pipe) and the silencer (none, a packed box, a straight-through one),
  and every length and bore along it: primaries, collector, mid pipe, split,
  crossover, balance pipe, silencer body, tailpipe and tip. An empty field
  shows its derived value in grey; a typed one is kept. A factory system's
  published dimensions go straight in, with no node editing afterwards.
- **An H-pipe.** Two pipes joined by a balance pipe at right angles, which
  carries whichever side pulses higher. In a custom exhaust it is a side
  branch, port `2` of a merge or a splitter.
- **The fuel system is a choice, on either cycle.** Port injection, direct
  injection, or a carburettor, on a four-stroke or a two-stroke (a diesel
  injects directly). A direct-injected petrol four injects on its intake
  stroke; on a designed K20 it makes 5 % more torque than port injection, from
  the charge the evaporating fuel cools. A carburetted four-stroke gets a
  car's fixed-venturi carburettor with an accelerator pump and a starter
  circuit, all sized from the engine; it starts, idles, and pulls from idle at
  part throttle.
- **A supercharger is a machine, not a fraction of a target.** A Roots has a
  displacement, a leak and a bypass valve the manifold's vacuum opens, so it
  boosts more as it spins faster and does no work at cruise; a centrifugal one
  reads its wheel's map. The designer offers both (*Centrifugal supercharger*).
- **The intake can be an open trumpet.** The Intake & fuel page chooses an
  airbox, a pod filter (the element on the throttle's mouth, no box) or open
  velocity stacks (a bellmouth, no filter).
- **An airbox on several throttles breathes through all of them.** With no
  snorkel authored, the box radiated through one throttle's bore; it now
  radiates through the bores' combined area. A Hayabusa's intake is 12 dB
  louder, a CP2's 6 dB; engines with one throttle or a snorkel are unchanged.
  A designed car's airbox now has a snorkel and a lip (designer values).
- **Compressor surge, off by default.** `compressor_surge` (or *Surge* in the
  turbocharger inspector) resolves the duct between wheel and throttle as
  Greitzer's model: a throttle shut on boost with no blow-off valve makes the
  air blow back through the wheel in bursts, about 13 per second on a 2JZ. The
  inspector also sets the blow-off valve's area. The reversal is in the
  physics; it is barely audible yet (the turbo's jet noise is tiny at that
  flow).
- **An engine of any size.** The designer and the configuration no longer
  stop at 20 litres and 50 cc: bores and strokes run from 5 to 1,000 mm, and
  every length, volume, mass and inertia scales with them (a 193 L marine six,
  a 71 L 28-cylinder radial and a 25 cc single design and run). The smallest
  engine is 10 cc, where the carburettor and the parts stop scaling. The dyno
  absorbs up to 10 MN.m (it stopped at 10 kN.m), the ECU's limits follow (a
  diesel's fuel to 125 g a cycle, idle from 50 rpm, boost to a pressure ratio
  of 6), and the 3-D view's exhaust editor takes 4-3,000 mm bores and 30 m
  pipes. The 32-cylinder ceiling stays.

- **The idle speed is set from the ECU page.** `idle.target_rpm` ("Idle
  target", 50-3,000 rpm) is the speed the idle governor holds with the
  throttle shut, on every injected engine, petrol or diesel, four- or
  two-stroke. It starts at the engine's `idle_rpm`, so nothing moves until it
  is changed, and it is saved with the engine's tables. Above `idle_rpm` the
  governor opens past its idle valve, as an electronic throttle cracks its
  plate: every catalogue engine holds twice its idle within 2 %. Below it, an
  engine whose closed-throttle leak alone outruns the target idles there.
- **A carburettor's idle is set with its idle stop screw.** A carburettor has
  no idle governor any more: `idle_screw_turns` (0-8 turns in, 1.5 nominal,
  "Idle screw" on the 3-D view's carburettor) holds the slide open and the
  engine idles wherever that air takes it. Turning it in raises the idle.

### Fixed

- **A designed engine reloads as it was designed.** Its closed-throttle leak
  was not saved, so a designed engine reopened from *My engines* ran on the
  0.6 mm2 default instead of its own (a designed 350 cc two-stroke twin,
  1,300 rpm target, idled about 2,360 rpm instead of 1,800).
- **The tachometer's red zone follows the ECU's rev limit.** It started at
  the authored `redline_rpm` whatever the tuner said; once `limits.rev_rpm` is
  moved, the red zone (and the RPM trace's line) starts there.
- **Two turbochargers spool faster than one.** Splitting a turbocharger into
  several (the designer's "Turbochargers" count) shrank the wheels' flow but
  kept the shaft speed and scaled the inertia with the flow alone, so a pair
  spooled exactly as the single did. Each unit is now the single scaled to its
  share of the air at the same tip speed: wheels 1/sqrt(2) the size, sqrt(2)
  faster, inertia as the fifth power of the size. A designed I4's pair reaches
  90 % boost in 0.43 s against the single's 0.52 s, with the same boost and
  torque.

### Changed

- **A diesel injects when its map says.** The ECU's advance is a diesel's
  start of injection (deg BTDC, editable in the ECU tuner), where it used to
  inject from a fixed 20 deg BTDC whatever the map. The ignition delay now
  runs from that injection, at Assanis et al.'s published value, and the burn
  loses heat to the walls as a diesel's does (Woschni's combustion term). The
  TDI's full-load firing peak falls from 231 to 156 bar, its fuel
  consumption from 171 to 191-210 g/kWh (a real one: ~195-210), and its torque
  at 2,000 rpm from 347 to 308 N.m (rated 320). A saved diesel keeps the
  ignition delay scale it was saved with: 3.0 was the old default, 1.0 the
  published delay (about 3 deg later combustion, under 1 % of torque).

## [0.5.0] — 2026-10-28

### Added

- **A Linux x64 release archive** (`EngineLab-<version>-Linux.tar.gz`) beside
  the Windows one; a release is published only when both platforms pass.

- **The spark is calibrated against knock.** `ignition.knock_limit_curve`
  holds the map under the knock-limited spark measured on the dyno at full
  load, scaled with the manifold pressure so part load keeps its map. The
  engine designer measures it for every spark-ignition design when it builds
  it (a few more seconds), and `EngineLabKnockLimitCalibration` measures a
  catalogue engine. The I5 now holds its 2.5 bar without the knock control
  pulling 8-12 degrees behind its map; its torque stays above the maker's.

### Changed

- **The simulation's worker threads follow the processors Windows or Linux
  lets EngineLab use.** Limited to two processors (process affinity), large
  engines ran four times slower than they can (a 2JZ at 0.3 x real time,
  now 1.3).
- **A two-stroke loses Blair's friction, not a four-stroke's.** It carried a
  valvetrain's and plain bearings' friction, 2.8 times what a rolling-bearing
  motorcycle two-stroke loses: the RD350 gains about 5 N.m at 9,000 rpm and
  designed two-strokes 13-17 %. Four-strokes are unchanged.
- The designer no longer lists valve, header or injector rows for a
  two-stroke: the model never read them.
- A two-stroke's idle air no longer stays open through a closed-throttle
  coast-down, and the RD350's idle air is refitted to the new friction (it
  idled at 1,436 rpm instead of 1,300). Its coast from the limiter to idle
  is slow, about 12 s: it has little to brake it.

### Fixed

- **High boost no longer makes the boost and the mixture hunt.** With the
  wastegate set past about 2.7-3.0 x, the boost control slammed the gate open
  and shut some 13 times a second: the boost swung 3.0 to 3.7 and lambda 0.58
  to 0.96 under load, whatever the intake, exhaust or injectors. The controller
  now widens its band with the boost it holds; every catalogue engine is
  unchanged.

## [0.4.2] — 2026-10-25

The tags `v0.4.0` and `v0.4.1` exist but neither was published. 0.4.0's
release build ran the hosted runner's compiler out of heap (C1060), which the
release workflow, unlike CI, did not resume on one build node; 0.4.1's tests
failed on a full V8 dyno sweep that the runner, sharing its processors with a
second test, could not finish in time (the first entry under *Fixed*). 0.4.2
is the first release with everything listed here.

### Highlights

- **Design an engine from nothing**: *New engine…* asks what it is and derives
  every other value, each with the rule behind it, and checks that this
  computer keeps it in real time before building it.
- **Two-strokes behave and sound like two-strokes**: scavenging follows the
  fresh charge's front, a slide carburettor, a power valve, an idle that
  misfires on its diluted charge, and one pipe per thread.
- **Engines knock**: the end gas autoignites, and the knock control holds the
  limit in steps as a production one does.
- **Backfires pop**, switched on in the Audio workshop: an overrun spark cut
  whose unburnt charge the next fired cycle lights in the pipe.
- **Linux x64** builds and passes the tests, beside Windows.
- More edits on the engine itself: compression ratio, port timing, the
  carburettor's jets, the clutch, two exhaust paths joined into one.

### Added

- **A two-stroke can breathe through a cylinder port**: the designer's
  *Intake* choice keeps the crankcase reed (the default) or puts the
  carburettor on a port in the barrel that the piston skirt opens around top
  dead centre, with or without a reed behind it.
- The 3-D view draws a two-stroke as one is built: a round crankcase without a
  sump, the exhaust leaving from its window in the barrel, the transfers in the
  barrel flanks, the carburettor where the intake is, and a power valve whose
  blade drops as it shuts. Click the exhaust port to fit or remove a power
  valve and to set its timing and speeds.
- The carburettor's jets are edited as the hole a Dellorto or Keihin jet is
  stamped with (hundredths of a millimetre), with the Mikuni flow number
  beside it; a new carburettor bore scales the main jet so the mixture holds.
- `EngineLabSceneExport --two-stroke-intake` draws every two-stroke with
  either intake.
- **Two-strokes can have a power valve** (`two_stroke.power_valve_*`): it
  lowers the exhaust port at low speed and lifts as the pipe comes in. The
  designer fits one to sport two-strokes; a designed 500 cc twin gains 20-39 %
  of torque between 3,250 and 5,750 rpm and keeps its top end.
- **Clicking a two-stroke's head or ports edits the port timing** (exhaust
  and transfer opening, with the boost port following the transfers) and the
  port widths; the engine restarts with them.
- **A carburettor is drawn and tuned in the 3-D view**: on a carburetted
  engine the throttle body becomes a carburettor (slide tower, float bowl),
  and clicking it offers its main and pilot jets, needle clip and air screw,
  taken by the running engine.
- **The compression ratio is edited by clicking the engine**: a cylinder
  liner, piston or head offers it beside the bore and stroke, on any engine
  (a two-stroke's included, and engines whose cylinders differ in size), and
  the running engine takes it (at once or over the ramp).
- **The clutch's capacity can be edited** on the gearbox, live: a boosted
  engine no longer has to slip on the designer's estimate.
- **Two exhaust paths can be joined into one**: the exhaust ports or a
  junction offer *Joined*, which gives the other path's cylinders a copy of
  this path's primary into its collector (a boxer six's two banks become a
  6-into-1) and restarts the engine.
- **New engine… designs an engine from nothing**: say what it is (four- or
  two-stroke, petrol or diesel, what it is built for, inline, V, flat, radial
  or W, any number of cylinders, bore and stroke or a displacement, natural,
  turbocharged or supercharged) and every other value follows, each shown with
  the rule behind it. *Advanced* sets the firing order, an uneven crank, a W's
  bank angles or any value by hand. An engine file can hold such a design.
  Before building, the design runs for a few seconds to check that this
  computer keeps it in real time, and asks first if it would not.
- `EngineLabDynoSweepHarness --advance-offset deg` shifts the whole ignition
  curve, to see how far an engine is from its best-torque timing.
- The 3-D view draws engines with more than two banks (a W16, a broad-arrow
  W12) as W engines, bank by bank, instead of as radials.
- `EngineLabSceneExport --catalog-root` exports another catalogue folder.
- `EngineLabRealtimeBudgetHarness --designer-probe` runs the designer's
  real-time check on each engine.
- **EngineLab builds and passes its tests on Linux x64.**
  `cmake --preset linux-gcc-release` (GCC 13 or newer) configures and builds
  the whole project with warnings as errors, and `ctest --preset
  linux-gcc-release` runs all 92 tests green; `linux-clang-release` does the
  same with Clang 18. Every push now compiles and tests both platforms.
  Windows stays the reference, and [docs/platforms.md](docs/platforms.md) says
  why a figure measured on one is not comparable with the other:
  floating-point contraction is pinned off so a Linux result matches MSVC's
  non-contracting `/fp:precise`, an unprivileged Linux run cannot raise the
  physics thread's priority, file names are converted through each platform's
  native encoding, the oversized `EngineRuntime` test fixtures moved off the
  stack because Linux has no link-time stack size, and the one test that
  builds real JUCE components runs under a window manager on `xvfb-run`.
  No Linux archive is published yet, and the GUI has not been reviewed on a
  Linux screen.
- **Two-stroke engines get a carburettor.** The designer fits a slide
  carburettor to every two-stroke it builds, one per cylinder, with jets sized
  from the engine (an RD350-sized design gets a 287 main and a 41 pilot; the
  real bike runs 260-290 and 30-40). The main and pilot circuits each run on
  their own depression, the needle clip and the air screw do what they do on a
  real one, and the fuel enters the crankcase with the air. Engine files carry
  it as `carburettor:` under `intake:` and under each intake path. A
  carburetted two-stroke runs richer than the injector did (lambda 0.74-0.84
  against 0.88-0.94) and makes 4-6 % less peak torque. The catalogue RD350
  keeps its injector.

### Fixed

- **An engine of three cylinders or more no longer crawls on a busy or small
  computer.** Its physics thread waited for its helper threads by spinning
  without ever giving the processor up, so whenever the threads outnumbered
  the free processors each step cost a whole scheduler time slice: a full V8
  dyno sweep took 61 s on two processors instead of 7, and never finished on
  one. It now hands the processor over (41 s on two); on the reference
  machine the real-time factor is unchanged within its noise.
- A backfire's pressure wave is no longer partly deleted in the exhaust:
  strong pulses were read too early by the pipes' wave-steepening and lost
  4-9 dB depending on where they burned, and a 100 kPa safety bound clipped
  every lit slug by about 3 dB. Without backfires the sound is unchanged, to
  the bit.
- `EngineLabAfterfireHarness` names an override outside the engine's limits
  (a `--late-spark` past +10 deg, a `--spark-cut` above 0.9) and exits,
  instead of crashing.
- **A two-stroke idles like one**: its idle charge is mostly burned gas left
  from the last cycle, and it now misfires on it, lighting about one
  revolution in three as a real one does, instead of firing every revolution
  like a four-stroke. Four-stroke idles and the default sound are unchanged.
- `EngineLabRealtimeBudgetHarness --free-run` measures designed two-strokes
  again: it cranked them at the dyno's full throttle, where they never
  caught, and every one read "hold not stable".
- **A two-stroke's intake is drawn as one is built**: per cylinder the
  transfer duct inside the barrel, then out of it a reed block, a short
  manifold and the carburettor a few centimetres from the reeds, and a rubber
  boot into one airbox all the carburettors share (above a V's valley). The
  carburettors were hidden inside per-crankcase boxes and could not be
  clicked; the crankcase is now the block's only.
- **A V motorcycle engine's gearbox no longer goes through the rear bank**
  (a designed V-twin or V4, and the catalogue Big Twin's, 16.6 mm inside a
  barrel): the case turns down behind the crankshaft until it clears the
  barrels.
- **The designer's real-time check failed every carburetted two-stroke**
  ("did not hold 5000 rpm"): it cranked the engine at full throttle, where a
  carburettor cannot start it. It now cranks with the throttle shut until the
  engine runs.
- The designer names the engine from what it is (*Two-stroke Inline Twin*)
  until a name is typed, instead of keeping *Inline Seven*, and its table's
  columns are headed *Quantity* and *Value*.
- A carburetted engine no longer draws, or offers to edit, injectors it does
  not have.
- The diagnostics say what a slow machine report needs first: the audio
  device's rate and the rate the sound is synthesised at, the audio callback's
  load (over 100 % it drops samples), and whether the physics thread is held to
  the performance cores and opted out of power throttling.
- An audio device set to 96 or 192 kHz (common on gaming headsets and external
  DACs) no longer costs two or four times the sound of a 48 kHz one: the engine
  is synthesised at 48 kHz, the rate it is voiced at, and upsampled to the
  device. At 192 kHz the sound took 95 % of the audio thread's time and dropped
  samples on a 2JZ; it now takes 22 %, as at 48 kHz. A 44.1 or 48 kHz device
  is unchanged.
- On a processor with performance and efficiency cores (Intel 12th generation
  and later), the physics thread and its workers are held to the performance
  cores, and the process opts out of the power throttling Windows applies to
  an app it judges in the background, which costs 41 % of the real-time
  factor on the reference machine. Not yet measured on a hybrid processor.
- A designed V or W engine shares one crank pin between the cylinders of a
  row, as real ones do; each had its own pin. A 90 deg V-twin now fires
  270-450 and a 45 deg one 315-405. Where a shared pin cannot fire six
  cylinders or more evenly (a 60 or 90 deg V6), the pins are split by the
  least angle that does. *Advanced* > *Crank pins* (`crank_pins` in a design
  file) forces shared pins or one per cylinder.
- The 3-D view drew two neighbouring crank throws pointing the same way as
  one (a V12's middle pair, a boxer four's).
- Small engines (50-250 cc) can be designed: the values the rules gave
  under the simulator's limits (flywheel, final drive, plenum, piston,
  throttle) are held at the limit, each saying so. A refused engine now names
  the value at fault and its range, instead of one generic line. A small
  throttle leaks less when closed, so small engines idle at their speed.
- The designer's real-time check no longer fails single-cylinder engines,
  whose speed swings within each cycle, nor engines the dyno cannot pull up to
  the measuring speed (it measures where they settle). When the check cannot
  finish, the box says so instead of "Not real time".
- A designed two-stroke's throttle (now its carburettor) is sized from the
  cylinder it feeds instead of from the whole engine, which gave identical
  125 cc cylinders a 16.6 mm bore on a single and 33.2 mm on a four. Singles gain
  18-29 % of peak torque; triples, fours and V4s lose the 6-9 % their oversized
  bores gave them; twins are unchanged.
- **Engines knock.** A boost and an advance that would destroy a real engine
  now knock: the end gas the flame has not reached is followed as its own
  zone, compressed from the seal, against an autoignition delay fitted on
  reference fuels in a knocking engine (Douaud-Eyzat), and the knock's
  intensity is the pressure that gas adds. The delay's prefactor is
  calibrated so that the catalogue's own spark maps sit at their knock limit,
  as a production map does: 10 deg of advance over a map knocks, and a 2JZ
  run that way at full load with knock control off knocks heavily. The knock
  control now works as a production one: it pulls the spark back in steps of
  about a degree while the engine knocks and gives it back at 1 deg/s, so an
  engine settles at its knock limit instead of sitting in light knock. The
  Audi I5 gets the intercooler its real engine has.
- **Every turbocharger is drawn.** With two or more units the 3-D view drew
  only the first; now each unit an exhaust path drives sits on that path's
  collector (a flat six's two banks get one each), and clicking one opens its
  own inspector, titled with its number and its path.
- A two-stroke saved as JSON keeps its scavenging loop length (it came back
  at the default).
- A two-stroke twin no longer fails to hold 3,500, 7,000 and 7,500 rpm on the
  dyno: the brake answered the crankshaft speed sampled at the end of each
  240 Hz frame, where a firing rate near 240 Hz (or 120) aliases into a slow
  wander. The dyno now holds the speed averaged over the frame.
- A designed carburetted two-stroke idles: its pilot jet was sized for about
  eight times the air a two-stroke idles on, so twins and triples flooded and
  stalled. The pilot is now sized from the air the idle path passes and
  follows it as the idle air opens, and each carburettor's idle bypass goes
  with the cylinder it feeds. Designed 1-4 cylinder two-strokes idle at their
  1,300 rpm; an RD350-sized design keeps a 35 pilot.
- A two-stroke's idle no longer hunts: the idle governor runs at half the
  gain on two-strokes, whose idle air passes the crankcase first. The RD350
  held 1,175-1,398 rpm with a 5 s period; now 1,284-1,325.
- Boost no longer burns the charge faster: the flame's turbulence follows the
  piston, not the intake pressure, so a boosted cylinder burns like a full
  unboosted one.

### Changed

- The build compiles JUCE once instead of once per executable: a clean
  Linux build takes 6 minutes instead of 15 on four cores.
- Engines with eight cylinders or more simulate their cylinders in parallel,
  with exactly the same result: 22-33 % more real-time headroom (a designed
  6 L V12 at 7,500 rpm 0.71 -> 0.93, the LS3 1.17 -> 1.43, the Merlin
  1.40 -> 1.86 on a 6-core desktop). `EngineLabRealtimeBudgetHarness
  --inline-cylinders` (and `--serial-publish`) keep the old serial passes for
  comparison.
- Two-stroke scavenging follows the fresh charge's front as it crosses the
  cylinder, integrated through the transfer window, instead of a fixed
  short-circuit share. A two-stroke held at one speed no longer hunts between
  4,500 and 6,250 rpm. Designed two-strokes' torque curves are smoother and
  2-14 % stronger; the catalogue RD350's curve now rises steadily to its peak
  instead of dipping at 5,750 rpm, at 12 % less mean torque, and it sounds
  different.
- Two-strokes simulate faster: each cylinder's expansion chamber is solved on
  its own thread, and a twin now uses a second thread. On a 6-core desktop,
  free-running, a designed twin goes from 1.53 to about 2.1 times real time,
  a triple from 1.30 to about 1.65, a V4 from 0.97 (slow motion) to about
  1.25. Torque moves by less than 1 %. Four-strokes are unchanged, to the bit.
  `EngineLabDynoSweepHarness` and `EngineLabRealtimeBudgetHarness
  --exhaust-whole` keep a two-stroke's exhaust as one network for comparison.
- **Backfires are switched on in the Audio workshop only**, for the engine
  running, and every engine loads with them off: a catalogue engine, a saved
  one, a script or a designed engine never turns on the overrun afterfire or
  the wet limiter, and switching them is not an edit to save. The *Audio
  Physics Lab 689 Twin* no longer pops or fires a wet limiter until you switch
  them on. Editing the running engine (a bigger bore, a designer, the JSON
  editor, a script reload) keeps them as the workshop left them; only another
  engine turns them off.
- **The *AFTERFIRE* switch pops like a real overrun**: instead of chopping
  retained fuel at 2 Hz, the ECU cuts the spark of most overrun cycles (70 %
  by default, fuel kept) and fires the others at 10 degrees, and the next
  fired cycle's exhaust lights the unburnt charge waiting in the pipe. On the
  *Audio Physics Lab 689 Twin* at 3,400 rpm that gives about 8 pops a second,
  16.6 dB over the engine, against 15.8 for a recorded bike. The physics group
  shows the spark angle, the pocket mixing time and the spark cut instead of
  the overrun fuel and the pop rate, duty and jitter. High revs (above about
  6,000 rpm) still pop rarely.

### Removed

- The old *New engine…* that changed the size of an existing engine: the
  designer replaces it.
- The `continuous_anti_lag` and `discrete_afterfire` afterfire strategies, with
  `overrun_fuel_fraction` and the `overrun_pulse_*` chopper: a file naming them
  loads with a clean fuel cut, and its old keys are ignored. A script that sets
  `exhaust_afterfire.enabled` or `exhaust_afterfire.overrun_fuel_fraction` is
  now rejected (unknown property). `EngineLabAfterfireHarness` loses
  `--force-demo`, `--fuel-fraction` and the `--pulse-*` flags.

## [0.3.1] — 2026-10-18

The tag `v0.3.0` exists but 0.3.0 was never published: its release build
failed the tests on the intermittent click fixed below (the Merlin's). 0.3.1
is the first release with everything listed here.

### Highlights

- **A new main window and a GPU 3-D engine view** in X-ray: pistons, valves,
  gearbox, turbo and routed pipes placed by the simulator's own kinematics,
  with the gas solver's pressure waves drawn on the exhaust and intake, and
  a microphone that follows the camera.
- **Live editing**: click a part to change it while the engine runs (exhaust
  and intake sizes, bore, stroke, rods, cams, flywheel, injectors, turbo,
  gearbox, the air), an **A/B** button to compare two versions by ear, and
  *Save engine* to keep the result.
- **Two-stroke engines**, with a Yamaha RD350LC-like twin in the catalogue.
- **Forced induction**: one to four turbochargers on a compressor map, an
  intercooler, an ECU boost table, and a turbo that can be fitted to any
  engine.
- **Driving**: a Drive section, automatic, dual-clutch, sequential and CVT
  gearboxes, cruise control, launch control, a progressive brake, display
  units and a datalogger.
- **New engine…** builds an engine from a running one; the ECU tuner edits
  blocks of cells with undo.

### Added

- Two-stroke engines (`cycle: two_stroke`, with a `two_stroke:` block for the
  port timings and widths and the crankcase compression): piston ports,
  crankcase pumping through a reed, one firing per revolution, fuelled as a
  carburettor is (no overrun fuel cut); the 3-D view and the inspector show
  its ports instead of valves and cams, and the engine language sets the ports
  (`two_stroke.*` keys). New catalogue
  engine: a Yamaha RD350LC-like twin with expansion chambers. Two-strokes
  run a finer real-time exhaust mesh (100 mm cells) so the chambers can
  work, reconstructed across their short cones; its load is its delivery
  ratio, not its crankcase pressure, and its exhaust is coupled to the
  cylinder every step from bottom dead centre to the transfers' closing.
  Known gap: it makes 29-33 N.m at 8,000 rpm (maker 37-40) and 34 kW at
  9,000 (maker 34.5 kW at 8,500); 25 mm cells, not real time, make 36.
- Launch control (`limits.launch_rpm` in the ECU, off by default): standing
  in gear with the throttle past half, the limiter holds the engine at the
  launch speed until the vehicle rolls.
- A datalogger (`Log` in the top bar, key `9`) records the main channels and
  the active limits to a CSV file while you drive or pull.
- New engine… (menu): build an engine from any engine that runs, with
  another bore, stroke, compression, redline or aspiration (natural or 1-4
  turbochargers). Injectors, throttles, plenums and clutch follow the new
  size; the result is saved under My engines.
- The turbo inspector (3-D view) sets the intercooler, the number of
  turbochargers and which one each exhaust path drives, and shows each
  turbocharger's speed, air share and map position.
- The ECU tuner edits blocks of cells: select with click, shift-click and
  ctrl-click, then step, scale by 5 %, smooth or interpolate them, with undo
  and redo. Its table list shows readable names.
- The Engine panel says what holds the engine back now: rev limiter, launch
  control, knock retard, hot coolant, boost at target, smoke limit...
- Turbo engines can have several turbochargers (`turbocharger_count`, up
  to 4), each exhaust path driving the one it names. A turbo fed by fewer
  cylinders spins slower and makes less of the air, as on a real engine.
  The compressor now follows a map: its boost falls as the flow rises, so
  spool at low engine speed changes a little (within 2.5 % at 2,000 rpm).
- New `intercooler_effectiveness` (default none). Catalogue engines do
  not use one: with it they make about 20-30 % more torque than the real
  engines, so treat its effect as relative.
- Peak firing pressure is tracked at every physics step and shown against
  the engine's structural limit (side panel); above it the engine is damaged
  and a critical diagnostic says so. The limit is `peak_pressure_limit_bar`,
  by default 120 bar naturally aspirated, 140 boosted, 200 for a diesel.
- A diesel's fuel pressure now changes its combustion: higher rail pressure
  mixes faster and burns harder. Its start of injection can be moved live
  from the injector in the 3-D view.
- Knock control is an ECU setting: `knock.retard_deg_per_intensity`, the
  spark retard per unit of knock (12 deg as before; 0 turns it off). Turned
  off, the 2JZ at full load runs 4 deg more advance and 2 % more torque at a
  higher knock. Knock still does not punish an over-advanced map as a real
  engine would (journal).
- CVT gearboxes: a car's belt CVT that creeps like a dual clutch, and a
  scooter's with a centrifugal clutch that idles free. The variator holds the
  engine at a speed set by the pedal (low when cruising, near peak power flat
  out). Pick `car_cvt` or `scooter_cvt`, or switch any gearbox to CVT from its
  inspector; the gear shows D.
- Display units: speed, distance, fuel consumption (L/100 km, km/L, MPG US
  or UK), fuel volume, pressure (kPa, bar, psi, absolute or gauge), torque,
  power, temperature, length, displacement, mass and air flow, chosen one by
  one or from a preset (Metric, Metric bar/PS, US, UK) in the `⋯` menu, under
  **Units**. Every readout, the dyno, the inspector and its edit fields
  follow them; the choice is kept in `units.json`.
- A **Drive** section in the left column: speedometer, gear, instant
  consumption (litres per hour when standing), a trip computer with its own
  reset, and buttons for gear down / up, brake, clutch and cruise control,
  each showing its key.
- An automatic gearbox for any engine (`8`, or the **Auto** button): it
  changes up early with a light foot and near the limiter flat out, kicks
  down when you floor it at low revs, and comes back to first when you stop.
  Changing gear yourself takes it back to manual; selecting first from
  neutral does not. `transmission.automatic_upshift_rpm` and
  `automatic_downshift_rpm` now default to 0, which derives them from the
  engine (before: fixed 6,400 and 1,650 rpm for every engine).
- Cruise control (right arrow, or the button): holds the road speed from
  30 km/h; the pedal overtakes it; the brake, the clutch, neutral or falling
  far under the set speed cancel it.
- The brake is progressive: holding the key (or the button) builds the
  pressure over about a second (three with `Space` held) and releasing it
  lets go at once.
- The part inspector edits any number of fields, shows each in your units,
  and says whether a change applies live or restarts the engine. The
  gearbox is editable from it: clutch and hand-over times, ignition cut,
  final drive and every gear ratio.
- Gearboxes can now shift the way real ones do (`transmission.shift_style`,
  changeable live in the engine file). `manual` is the driver's lift and
  clutch, as before. `sequential` is a motorcycle or race dog box: an upshift
  through a quickshifter cuts the ignition for a set time
  (`quickshifter_cut_s`) with the clutch left in, and an auto-blipper revs
  the engine to the lower gear's speed on a downshift. `dual_clutch` hands the
  drive from one clutch to the other with no torque gap. The CP2 engines now
  shift up through a quickshifter (65 ms cut): the drive comes back in about
  20 ms instead of 55 ms through the clutch. Every other engine is unchanged.
- The 3-D view draws the gearbox: a car's in line behind the flywheel, a
  motorcycle's behind the crank with its clutch pack and sprocket. Each
  gear pair turns at its own ratio, and a blue collar slides against the
  engaged gear. Click it to see the gear, the ratio, the clutch slip and the
  road speed, to change the shift style (manual, quickshifter, quickshifter
  and blipper, dual clutch) and to set the shift time and the
  quickshifter's ignition cut; the running engine takes them.
- A turbo can be fitted to any engine: click an exhaust part (or the turbo)
  and switch *No turbo* to *Turbo*. It is sized for the engine (its
  displacement, redline and compression: about 0.5 bar on a high-compression
  engine, more on a low one), sits on the collector, and the engine
  restarts. A CP2 goes from 54 to 80 kW. The ignition map stays the engine's,
  so it may knock lightly at boost. On engines without a collector (LS3,
  Big Twin) the turbo works but is not drawn, and the Big Twin overboosts.
- An **A/B** button in the top bar (key 7) keeps two versions of the
  running engine. Switch to B, change the cams, the exhaust or the air, then
  switch back and forth to hear the difference at once. Each version keeps
  its own edits and its own ECU tables. Parts that cannot change live
  (the firing order, for example) restart the engine. Choosing another
  engine or reloading its file starts again from A.
- Gearbox and vehicle edits in the JSON editor (ratios, final drive, mass,
  tyres, clutch) are taken while the engine runs, without a restart, as long
  as the number of gears stays.
- Change the air while the engine runs: click the cylinder block and set
  the altitude and the temperature. At 2,000 m and 35 degC the CP2 loses
  27 % of its torque, the turbocharged 2JZ 20 %: its wastegate holds the
  same boost above the outside pressure, as a real one does.
- Change the camshafts while the engine runs: click an intake or exhaust
  valve for its cam's duration and lift, or the cylinder heads for the cam
  timing (intake and exhaust centrelines, with the overlap shown). The
  valves glide to the new cams over 3 s, or take them at the next cycle.
  Switching a variable profile (VTEC) on or off still restarts the engine.
- Change the flywheel while the engine runs: click the crankshaft in the
  3-D view and set its inertia (crank and flywheel). A lighter one revs up
  and down faster. Ignition limiter and afterfire settings edited in the
  JSON editor are also taken live now, without a restart.
- Change the connecting rods' length while the engine runs: click a rod in
  the 3-D view. The compression ratio stays (the deck moves with the rod),
  and the change glides or lands at each throw's gas-exchange TDC, like the
  bore and stroke. An engine with articulated rods (the radial) keeps its
  rods.
- Individual throttle bodies: `individual_throttles: true` in an engine's
  intake puts one plate in each runner instead of one ahead of the plenum,
  at `throttle_distance_from_valve_mm`. The plate is a real restriction in
  the 1-D runner: choked when nearly shut, free when wide open. No catalogue
  engine uses it yet, and the intake sound and 3-D view still show a single
  throttle.
- 3-D engine view rendered on the GPU, replacing the 2-D cutaway: pistons,
  rods, crank throws, valves and flames follow the simulator's kinematics and
  turn at the simulated engine speed. X-ray or solid block, four layers,
  front / side / three-quarter views, an orbit camera, real time, 1:50, 1:250
  or frozen playback, and a per-cylinder cycle panel. The settings menu offers
  a 30 to 240 fps cap or unlimited, VSync, motion blur and 4× anti-aliasing.
  The 2-D cutaway stays available there, and is used automatically without
  OpenGL 3.2.
- The 3-D view lays out the exhaust and intake from the engine's
  configuration: every component of the exhaust graph with its length,
  diameter and volume, and the runners, plenum, throttle bores, airbox and
  inlet duct of each intake path. A new *Exhaust* camera view frames the whole
  system. An outlet is drawn as the open end of its pipe (a short collar
  with a rolled lip), not as a closed can.
- The exhaust and intake show the gas solver's pressure waves at the crank
  angle on screen (in slow motion, the latest cycle at that angle): violet below each
  cell's running mean, grey at it, orange to pale yellow above, with a legend
  giving the scale. Exhaust walls glow red above 798 K, and an afterfire lights a
  flame at the outlets.
- Click a part in the 3-D view to inspect it: its authored dimensions and, for
  an exhaust duct, the solver's pressures and temperatures in it. For an
  exhaust or intake duct, an oscilloscope traces the pressure of the clicked
  cell over the engine cycle, recorded at every solver step.
- Resize an exhaust component from the 3-D view: length and diameter
  steppers in the part inspector. Each press is heard a quarter of a second
  later, and Reset goes back to the size the part had when it was selected.
- Exhaust changes no longer restart the engine. A resize from the inspector or
  an Exhaust editor change that keeps the same pipes and junctions reaches the
  running engine: speed, load, temperatures and the ECU carry on, the gas stays
  where it was, and the sound crossfades to the new exhaust in 0.2 s. A change
  of topology (adding or removing a component) still restarts the engine.
- *Exhaust waves* in the 3-D view's settings: *Fine* remeshes the running
  exhaust with 180 mm cells instead of 360 mm, so the gas field and the
  oscilloscope show the waves' real shape, at 13 to 20 % less simulation
  headroom. The engine keeps running through the change.
- *Pressure waves* in the 3-D view's settings: *Hidden* (the new default,
  nothing flickers), *Pulsation strength*, a steady map of how strongly each
  part of the exhaust and intake pulses, or *Live pulses*, the moving waves.
  The Gas flow layer shows the strength unless *Live pulses* is chosen.
- Slow the simulation itself from the 3-D view: *0.25x* and *0.5x* slow the
  physics and the sound together. The picture-only slow motion is now labelled
  as a stroboscope (*Strobe 1:50*, *Strobe 1:250*, *Freeze*).
- Type a size in the part inspector: click the value, type, Enter applies.
  The steppers stay for small steps.
- Save an engine as it is. *Save engine* in the `⋯` menu writes the running
  engine with every setting (exhaust, intake, cylinders, turbo…) and its ECU
  tables; it is then listed under *My engines* in the engine menu, kept in
  `%APPDATA%/EngineLab/engines`. Saving does not restart the engine. *Delete
  saved engine…* moves it to the recycle bin.
- Switching to another engine no longer loses your edits: an edited engine
  keeps them for the session, and the engine menu marks it. A dot on the
  engine picker shows that the running engine differs from the one loaded;
  *Return* reloads it as it was.
- *Export engine* in JSON writes the ECU tables beside the engine
  (`<name>.ecu.json`), and *Import engine* reads them back. An exported engine
  keeps its voicing.
- Injector and turbo settings edited in the JSON editor no longer restart the
  engine: it takes them while running, and its turbo sound follows. A change
  of injection mode, of turbo type or of blade count still restarts it.
- The intake's sizes too: runner length and diameter, plenum volume and
  throttle bore are taken while running, sound included. Adding or removing
  a path, a throttle or the airbox still restarts.
- *Microphone on the camera* in the 3-D view's settings (on by default):
  the sound is heard from where the camera is, and follows it smoothly as it
  moves. The exhaust is heard from its drawn tailpipe, the intake from its
  drawn mouth and the turbo from where it is drawn, no longer from the middle
  of the engine; switched off, the usual listener comes back.
- In the 3-D view, click an intake runner, the plenum or the throttle to
  resize it; the intake ports (or the combustion, for direct injection) for
  the injectors' flow and fuel pressure; the turbo for its wastegate and
  turbine; the supercharger for its pressure and drive ratios. Each edit is
  taken by the running engine.
- Change the bore and stroke while the engine runs: click a cylinder liner or
  a piston in the 3-D view. The size glides over 3 s by default, or each crank
  throw takes it at its next gas-exchange TDC. The number of cylinders, the
  layout and the fuel still need a restart.
- Exhaust and intake pipes in the 3-D view are routed like real ones: they no
  longer pass through each other, the engine or the intake, bend no tighter
  than 1.25 diameters and keep their authored length. A collector is wide
  enough for its primaries, which enter it side by side along its axis; long
  primaries meet behind the last cylinder, and the two Y pieces of a 4-2-1 sit
  side by side.
- Turbocharged engines show their turbo in the 3-D view, bolted to the
  collector: the exhaust enters the turbine volute and leaves through the
  exducer, and both wheels turn at the simulated shaft speed. Click it for the
  shaft speed, pressure ratio, wastegate opening, turbine and compressor power,
  and how the solver models it.
- The Merlin's supercharger is drawn between its airbox and its throttle, with
  the charge pipe to the throttle; its impeller turns geared to the crank.
  Click it for the drive ratio, impeller speed, pressure ratio and power.
- The injectors are drawn in the 3-D view, one per cylinder: in the runner
  for port injection, in the head for direct injection. A click shows their
  window, duty cycle, fuel per cycle and wall film, and edits their flow and
  fuel pressure. The side panel's Telemetry tab gains a *Fuel injection*
  section with a *Show in 3-D* button.
- Ctrl+S saves the engine and Ctrl+Shift+S saves it under another name; S
  with Ctrl held no longer cranks the starter.
- Quitting (the window's close button or Escape) with edits not saved asks
  first and names the engines that would lose them.

### Changed

- The boost of a turbo engine now lives in the ECU: a boost target table by
  engine speed (`boost.target_gauge_kpa`), flat at the engine's wastegate
  setting by default, so a tuner can taper or raise boost through the rev
  range. The 3-D view's wastegate setting moves the whole table.
- Exhaust collectors no longer sound muffled. A collector without an
  authored volume behaved as a 2-litre chamber, which cut 0.5-5 kHz by up
  to 19 dB on most engines; it now holds only what its pipe sweeps. Engines
  that author a collector box (MT-09, MT-10) are unchanged. Power moves by
  at most 2.4 %. Resizing a collector box in the 3-D view now scales its
  volume.
- Motorcycles accelerate like motorcycles: their wheels, chain and clutch
  had a car's inertia (the equivalent of 230 kg more bike in first). The
  MT-07 now does 0-100 km/h in 3.9 s (published 3.85 s, before 5.9 s). The
  most powerful bikes are now quicker than real ones, which wheelie: there
  is no wheelie limit yet.
- The dual-clutch gearbox no longer uses the clutch key: it launches on its
  own clutch, creeps at idle (stops on the brake) and never stalls. It also
  refuses a downshift that would over-rev the engine, as a real one does;
  manual and sequential gearboxes still let you do it.
- A dual-clutch upshift under load now retards the spark (up to 20 deg,
  `transmission.dual_clutch_upshift_retard_deg`) while the clutch pulls the
  engine down, as production dual clutches do: the push after the shift is
  shorter. Its effect on the sound has not been listened to yet.
- The exhaust now radiates into the surrounding air rather than into its own
  hot gas, as a real tailpipe does. Hot engines get louder relative to cool
  ones (+2.5 to +11.7 dB near redline, the CP2 least), and the exhaust stands
  out more against the jet and intake noise. The monitor's full scale moves
  from 134 to 140 dB SPL so the loudest engines stay clear of the safety
  limiter; the CP2 keeps roughly its old level.
- The engine runs warm from the start: coolant and oil are held at 90 and
  100 degC, as on a dyno cell, so every run and every A/B comparison is made
  at one temperature (before, every engine started at 22 degC and warmed up
  over many minutes). Click the cylinder block to switch to realistic
  temperatures, which start cold and warm up. The sound barely moves (within
  0.6 dB across the catalogue).
- Realistic temperatures now behave like a real engine: it warms up in
  minutes rather than never (a CP2 idling in still air reaches 80 degC in
  about 18 min; on the dyno it is warm after one or two passes), the
  thermostat holds it near 90 degC, a fan comes on at 100 degC, and riding
  cools it. On the dyno a cell fan blows on it, so repeated passes level off
  instead of climbing. The block's inspector shows when the fan is on.
  Air-cooled engines (Aircooled, Big Twin, Radial) have no radiator fan; the
  Aircooled's blower follows the engine speed, and air-cooled engines hold
  their oil near 90 degC through an oil thermostat (the Big Twin no longer
  stays near 40 degC on the dyno).
- The turbocharged cars' exhausts have their real length (about 3.4 m from
  port to tip, like the other cars): a 2.2 m mid pipe behind the turbine.
  Spool and power stay within a few per cent. The sound changes: 2JZ about
  6 dB louder and darker, I5 3 dB louder, EJ25 2 dB and TDI 4 dB quieter and
  brighter.
- The mechanical sound layer is off by default on every engine; its fader
  still turns it back on. The mix gets quieter where it was loud (I5 and 2JZ
  about -5.5 dB, Hayabusa -2.8 dB) and less bright. The starter keeps its own
  fixed level, so it is heard on every engine while cranking.
- The turbocharger's turbine sits in the exhaust gas network, on the
  collector, instead of narrowing the tailpipes: every pulse crosses it, it
  takes its work from the gas, and the downpipe carries cooler gas at the
  turbine outlet pressure. The old model overstated the turbine's power, so
  the catalogue turbine areas are re-fitted to the rated curves (2JZ 600,
  EJ25 500, I5 450, TDI 280 mm2). The turbo engines sound different: the
  EJ25 2.7 dB quieter and darker, the TDI 3 dB louder, the I5 1.3 dB louder.
- The exhaust and the intake manifold spread their pipes over the
  simulation's worker threads, with bit-identical results. At 95 % of the
  limiter with audio, every catalogue engine now runs above real time: the
  LS3 at 1.07 (0.95 before, 1.05 with the 3-D view open) and the Merlin at
  1.40.
- Intake valves are a characteristic boundary on the runner: the trapped
  charge no longer depends on the solver's internal time step (it lost up to
  11 % before). The cylinders exchange with the intake network every 330 us,
  with the network running ahead of them, instead of on every sub-step. The
  LS3 and the Merlin are back above real time (1.08 and 1.15 at 5,000 /
  3,040 rpm, from 0.78 and 0.80). Torque curves and the sound move: most
  engines by less than 4 % in level, the 2JZ -15 %, the EJ25 -11 % and the
  Hayabusa +19 %. The Merlin no longer drives its limiter at steady load
  (pre-limiter peak 1.51 -> 0.66 of full scale).
- Exhaust junctions take the same explicit step rule as the pipe cells
  around them. A compact X crossover no longer halves the step of the whole
  exhaust: the LS3 runs 13 % faster near its limiter, with the same torque
  and sound. The Exhaust editor's cost estimate uses the same rule.
- Catalogue exhausts run their real length from port to tip: 3.0-3.5 m
  under the naturally aspirated front-engined cars, 1.6 m behind the
  rear-engined flat-six and 1.2-1.5 m on the motorcycles. They used to end
  0.9-1.3 m from the port. The turbocharged cars keep theirs: the solver's
  turbine then sat at the outlet, and a longer pipe ahead of it slowed the
  spool.
  The manufacturer torque and power points move by less than 5 %. Exhaust
  presets and paths gain `midpipe_length_mm` and `midpipe_diameter_mm`.
- The two pipes leaving an X crossover turn away from each other at once in
  the 3-D view instead of running through each other.
- New main window. A top bar holds the engine picker, the run state and the
  Exhaust, ECU and Audio windows. Engine controls and a vertical throttle with
  1/10/20/100 % presets are on the left. The engine view sits in the middle with
  layer tabs, and the tachometer and six live readouts run below it. A tabbed
  side panel shows the dyno, telemetry, audio mix and diagnostics, and a status
  bar shows faults and real-time counters. The old full-screen pages
  (load simulation, mixer, oscilloscope, physics debug) are now side-panel
  tabs, and `Tab` cycles through them.
- Edit JSON, import/export, dyno CSV export, key bindings and full screen moved
  to the `⋯` menu in the top bar.
- One dark theme for every window, with key caps shown on the controls
  they trigger. Inter and JetBrains Mono are embedded, so the interface looks
  the same on every machine.

### Removed

- The *Manual load* slider: the dyno and the vehicle load the engine.

### Fixed

- No more full-scale clicks in the exhaust when the physics thread falls
  briefly behind on a busy machine (heard intermittently on the Merlin): a
  late frame's sound is now played across the gap instead of being skipped.
- A stalled engine left in gear no longer rolls the car backwards: its
  friction was passed through the clutch as a drive torque.
- A coasting car now comes to rest: below 1 cm/s it used to creep on for ever.
- A two-stroke engine file that leaves out the crank offsets now spaces its
  cylinders over 360 degrees. Before, a twin got 0 and 360 degrees: both
  cylinders fired together.
- The "injectors saturated" limit no longer lights up on a healthy engine at
  full load: it is now judged on the last completed cycle, not on the part of
  the window elapsed so far.
- The dyno now sweeps up to the rev limiter you set in the ECU tuner. Before,
  it always stopped under the engine's original limiter, whatever the tune.
- Over-rev damage now starts just past the active rev limiter, not at the
  redline: an engine on its limiter takes no damage, and a downshift that
  throws it past the limiter does. The redline is only a mark on the
  tachometer.
- Holding the clutch while changing gear now makes the shift yours: the gear
  changes at once and the auto-blipper, quickshifter and torque cut stay out
  of it. Before, the blipper opened the throttle with the clutch pulled.
- A throttle blip no longer risks stalling the engine on its way back to
  idle. Warm, the 2JZ fell to about 520 rpm (target 760) and the Audi I5,
  Big Twin and Aircooled nearly as low; blipped in the first seconds after a
  start, the LS3, the Merlin and the Radial stalled. Every catalogue engine
  now stays above about 0.8 x its idle speed. The idle also comes back down
  after a blip: the EJ25, CP4 and TDI could hang at 1.4-1.5 x idle.
- Dyno passes no longer cost power for good. Every engine knocks lightly at
  full throttle, and that light knock was counted as damage: each pass took
  0.3-0.5 % of power that never came back. Only severe knock damages the
  engine now. Known limit: warm, the EJ25, the I5 and the Big Twin can stall
  on a full-throttle launch straight from idle (about 1 launch in 5 for the
  EJ25); give them some revs before letting the clutch out.
- The TDI no longer surges at full throttle from 2,500 rpm (torque swinging
  by up to 32 % four times a second, which looked like misfires on the
  dyno). Its boost controller oscillated once the turbine sat on the
  collector; every turbo now uses a proportional-integral boost controller
  and holds its wastegate pressure exactly.
- The CP4 no longer drops below real time on the limiter or when the throttle
  is shut after it (0.73-0.80 on lift-off before, 18 ms late at worst). During
  valve overlap, the intake side drained the chamber at the previous window's
  rate of hot exhaust gas while it was refilling with cold charge, down to
  0 K, and the solver retried its step thousands of times per second. Every
  catalogue engine now stays at or above 0.99 through a limiter blip. Torque
  curves move by 1.1 % at most, the sound by less than 3 % in level.
- No more isolated clicks in the exhaust sound of the Merlin at full load and
  of the Radial at its catalogue point. The high-band valve source switched on
  for a few milliseconds whenever one crank-angle sub-step was shorter than
  the others, then off again; it now follows the slowest recent sub-step rate.
  The level of every catalogue engine is unchanged.
- Torque curves no longer swing from one 50 rpm step to the next because of
  the solver. The intake runners amplified their own waves, the cylinders
  exchanged gas with the plenum up to 400 µs late, and the crank step could
  overrun its angle as the engine accelerated. Adjacent steps now differ by
  2-3.5 % on the K20 (8.8-11.4 % before) and about 2 % on the CP2. The 2JZ
  gives 416 N.m at 4,000 rpm (369 before; Toyota: 427), and the Hayabusa's
  maximum falls from 178 to 153 N.m (Suzuki: 138). The dyno discards a whole
  720° cycle when the solver faulted during it. Cost: the LS3 and the Merlin
  no longer run in real time on the development machine (about 0.78 and
  0.80 of real time, against 1.14 and 1.45 before).
- The K20's VTEC switches once per camshaft revolution on a common base
  circle, instead of on the instantaneous engine speed with its valves open
  (up to 106 switches per second per cylinder around 5,800 rpm).
- The exhaust is coupled to the cylinders at least every 125 µs, as
  intended. The interval could run half a sub-step past it, and switch
  between one and two sub-steps from one frame to the next. The level of
  some engines moves (CP3 +16 %, CP4 -19 % in-duct pressure, flat-six +10 %,
  LS3 -4 %); the K20 needs 7 % more CPU.
- The 2JZ's turbo holds its ~0.9 bar to the limiter. Its wastegate was too
  small to bypass the exhaust at high speed: fully open from 5,500 rpm, the
  boost ran to 246 kPa at 6,000 rpm (and 297 kPa at 6,500). It now holds
  190-194 kPa, and the rated power falls from 275 to 259 kW (Toyota: 239 kW).
  The sound changes only above about 5,000 rpm under load.
- The `⋯` menu showed `â€¦` instead of an ellipsis (Save engine…, Import
  engine…) and an impulse response load error `Â·`; a test now refuses such
  text in the sources.
- A stopped engine's intake no longer churns. From rest, every engine rang
  its intake runners to ±14 to ±111 kPa within a second, which the 3-D view
  showed as an intake flashing as if the engine ran. Behind a stopped crank
  the valves now pass no gas and the runners stand at their plenum's
  pressure. The sound of a running engine is unchanged.
- The EJ25's four primaries now meet in one collector feeding its one turbo,
  then one silencer and outlet. Its two banks used to be separate exhausts,
  one of which bypassed the turbo in the 3-D view. The sound changes (about
  2 dB quieter, darker, mono); the turbo no longer overshoots its boost at
  the top of the range (402 instead of 462 N.m at 6,000 rpm, closer to the
  WRX STI's rating) and spools later at 2,000 rpm (313 instead of 359 N.m).
- The dyno's run name no longer keeps the keyboard: Enter, Escape or a click in
  the 3-D view hands it back to the throttle and the other engine keys.

## [0.2.0] — 2026-10-04

### Added

- Prebuilt Windows release archive (`EngineLab-<version>-win64.zip`) with the
  Visual C++ runtime included, built and published by GitHub Actions on every
  version tag.
- Physical exhaust afterfire with discrete fuel packets, a thermochemical
  ignition delay (engine schema 8), a > 4 kHz crack layer driven by the reaction,
  a mixer switch and a warning when the retained fuel is below the lean limit.
- Directional X-pipe (`crossover`, engine schema 9), passive side-branch
  resonators, tapered ducts, homogenised catalyst substrates and packed mufflers.
- Cycle-authoritative dyno measurement, dense validated ramps and persistent
  dyno sessions.
- Afterfire harness, geometry sensitivity harness and blind A/B clip renderer
  with per-condition reference windows.

### Changed

- The whole project is now in English: user interface, diagnostics, tool
  output and documentation.
- Idle and starting were reworked: port-injection pulse sized
  once per cycle, fuel pushed back past the throttle kept in the airbox, start
  fuel reserve limited to cranking.
- AFR, dyno metrology, intake continuity and DFCO recovery fixes.
- Turbo shaft energy is conserved; output-chain diagnostics report honestly.
- Repository reorganised around a written [vision](VISION.md); the dated
  measurement history moved out of the tree to the `archive/docs-2026-09` tag.

### Fixed

- Stalls on a standing start caused by flooding.
- Port-injection ratchet at idle.
- Labels with a middle dot (dyno axes, ECU tuner status, gauges) showed `Â·`.

## [0.1.0] — 2026-08-06

First public pre-release.
