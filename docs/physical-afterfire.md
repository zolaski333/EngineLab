# Physical afterfire in the exhaust

EngineLab's afterfire is neither a sample nor added noise. Unburned fuel and
oxygen leave the cylinder into the quasi-1D network; a local reaction then
releases energy in the cell or junction where the conditions are met. The
pressure rise travels through the same acoustic DAG, the same collectors,
mufflers and outlets as the normal blowdown.

**Status (reopened 2026-12-24 at the owner's request, `docs/journal.md`).** The
profile of 2026-10-25 popped on the Lab Twin only; on the road engines it gave
clicks or nothing. Four causes, each measured and fixed:

- *the mixture*: the overrun was fuelled for the charge the cut cycles had
  left in the cylinder, not for the air it drew. The K20A ran at AFR 4, 97 %
  of its cycles misfired and the exhaust released 0 kJ in 3 s;
- *the air*: a shut throttle leaves 2-8 % of a charge, under 50 J of fuel a
  cycle, and too little flow to clear the port film for 2 s;
- *a steady flame*: once lit, the cells burnt the cut charges at their mean
  mixture without a pause (75-90 % of the heat), and no pop stood out;
- *the edge*: a first-order burn starts at its highest power, a pressure step,
  and a pocket was heard as a point: carried into the next pipe, or out of
  fuel, it dropped its whole jump within 0.1 ms. The 2JZ's pops held 9 dB
  more at 4-8 kHz than at 120-500 Hz and hit full scale.

An overrun now gives separate, irregular pops 10-14 dB over the engine. Below,
what each octave holds against 120-500 Hz (dB, energy of the 90 ms after each
onset); the recordings are three CC0 ones of real backfires.

| | 0.5-1 kHz | 1-2 kHz | 2-4 kHz | 4-8 kHz |
|---|---|---|---|---|
| recordings | -15 to +3 | -26 to -7 | -31 to -21 | -42 to -33 |
| K20A | 0 | -7 | -15 | -29 |
| 2JZ | -2 | -22 | -30 | -30 |
| LS3 | -1 | -10 | -18 | -36 |
| Audi five | -5 | -14 | -27 | -40 |
| EJ25 | -3 | -12 | -26 | -32 |
| Big Twin | -12 | -26 | -39 | -55 |
| Hayabusa | -3 | -3 | -14 | -23 |
| CP3 | -6 | -10 | -20 | -37 |
| CP4 | -9 | -10 | -26 | -43 |
| flat-six | -2 | -10 | -20 | -33 |

The wet limiter burns by the same law: held on it, the LS3 and the K20A went
from a flame that never stopped (over 1 kW 99.7-100 % of the time, the output
at full scale) to separate pops (23-24 %, peaks 0.53 and 0.42 of full scale).
Its soft cut counts firings and lasts as long as the engine is held, so its
charges may pop only in one slot of 1/120 s in three, scattered by a hash; in
the others the exhaust oxidises them unheard, as under load. Without the slots
they run into one flame again (98-99 % of the time; journal 2026-12-26).

A pop is as bright as its silencer lets it be: the flat-six without one and
the CP3 with an unpacked can held -6 and -14 dB at 4-8 kHz until 2026-12-25.
Check the packing before the burn when an engine's pops sound like clicks.

Not solved: the Hayabusa's pops stay brighter than the recordings. A fired
cycle lights only the pockets of its own primary, which is always full, so
the CP3's and the flat-six's pops are nearly equal (3 dB between the loud and
the quiet ones; the recordings 4, 5 and 14). Below `overrun_minimum_rpm`
(2,500) nothing pops, so the V12 and the radial never do.

## Backfires are a listening switch, not an engine property

Backfires (overrun afterfire and the wet rev limiter) are turned on only from
the Audio workshop, for the engine running, and are off whenever an engine is
loaded. `disableBackfires()` (`EngineTypes.hpp`) clears the strategy, the
`enabled` flag and `ignition.limiter_keeps_fuel`. It is applied:

- when the application switches engine (catalogue, saved, designed or built);
- when an engine is saved or read back (`SavedEngines.cpp`);
- in the "modified" comparison (`EngineBaseline`), so the switch is never an
  edit.

An edit of the running engine keeps them: `keepBackfires()` gives every edit
(the 3-D view's bore or stroke, a designer, the JSON editor, an A/B switch, a
script reload) the running engine's switch and calibration, because those hold
copies made before the workshop's last change. Only another engine resets them.

The calibration under the switch (temperatures, times, spark angle and cut,
pocket mixing) is part of the engine and is saved. Engine files can still carry the
activation keys and a script `ignition.limiter_keeps_fuel` (the serializers
read them, and the `EngineLabAfterfireHarness` measures them), but the
application drops them.

## ECU strategies

- `clean_dfco`: clean fuel cut, no fuel retained (the default);
- `late_spark_overrun`: what the Audio workshop installs, a "pops and bangs"
  map. On a shut throttle the ECU keeps the fuel, metered for the air the
  valves deliver, and fires it at `overrun_spark_advance_deg` (negative is
  after top dead centre, past the map's -10 deg floor), and cuts the spark of
  most cycles, each drawn on its own, fuel kept. `overrun_firing_rate_hz` is
  the number of cycles a second it still fires, over the whole engine, so
  about the pops a second whatever the speed and the cylinder count; at zero,
  `overrun_spark_cut_fraction` is the share it cuts. `overrun_air_charge`
  holds the plate at the opening that passes that share of a full charge
  (choked; zero: shut). A late spark's flame is still burning when the exhaust valve opens; a
  cut cycle's whole charge leaves unburnt and waits in the primary for the
  next fired cycle's exhaust. The cut is drawn apart from the misfire draw and
  only while the overrun map runs, so no other engine's misfire sequence
  changes.

A tuner limits that map in the ECU tables (`docs/ecu-tuning.md`, *Pops and
bangs limits*): a duration after the lift-off, a decay after it, a maximum
engine speed and a minimum coolant temperature, all 0 (off). They decide
only when the ECU keeps the fuel and the late spark; outside them the
overrun is the clean fuel cut, and nothing in the exhaust changes.

The retained-fuel strategies (`continuous_anti_lag`, `discrete_afterfire`, with
`overrun_fuel_fraction` and the `overrun_pulse_*` chopper) were removed on
2026-10-24: the discrete rhythm was the chopper's 2 Hz, not the physics', and
the retained charge, mixed into 0.25 m cells, never burned on the lab Twin. A
file that still names them reads as `clean_dfco`, and the old keys are ignored.

## Unburned pockets

A production four-stroke cell is 0.25-0.30 m long. Mixed into it, a cylinder's
unburnt charge (equivalence ratio about 1.2) and the air the tailpipe draws in
average to 0.3-0.45, below the 0.45 lean limit: nothing burns, cell by cell.
`pocket_mixing_time_s` (zero: off) keeps that charge, at exhaust valve opening,
as one pocket per cylinder (`ExhaustGasNetwork::emitUnburnedPocket`, at most 32
per network) with its own composition and temperature:

- it is carried at the local gas velocity, from duct to duct and through
  junctions, and leaves at the outlet;
- its temperature relaxes to the host cell's over the mixing time, and after
  three of them it has mixed into the cells;
- it lights from its own temperature (the same Livengood-Wu integral as a
  cell), from a burning host cell, or when its cylinder's next cycle fires
  (half burnt or more at exhaust valve opening): that exhaust leaves at
  2,000-2,200 K and lights every pocket waiting in the cylinder's port element
  (`igniteUnburnedPockets`). It is checked against the flammability window on
  its own equivalence ratio;
- it burns out of the fuel and oxygen its host cell actually holds, so it adds
  no mass; the released heat is a source like any other. With
  `burn_duration_s` it burns as a front crossing it: a Wiebe law of form 2,
  that long near stoichiometry and up to 2.9 times longer at the limits, and
  the cells' own mixture does not react beside it. At zero it burns at the
  reaction time constant, as the cells do.

The cells must not burn beside a front: numerical diffusion spreads a pocket
over its neighbours far faster than a pipe mixes it, and that spread mixture
held a flame that never went out (LS3: 105 kW, 98 % of the overrun over
1 kW). Under load, and in anti-lag, the cells' law is the one that runs.

Pockets are emitted only while an overrun afterfire, a wet limiter or a dual
clutch's upshift is active, so a loaded engine is bit-identical with or
without them.

A pocket is bookkeeping, not mass: `emitUnburnedPocket` writes only its slot,
and the fuel and oxygen it tracks are already in the cells, which the
cylinder's valve flow filled. A refused pocket loses its ignition, induction
and flame tracking; its fuel stays in the cells and burns only if a cell's own
mixture allows it. `ExhaustGasNetwork::unburnedPocketCounters()` (summed over
the parts by `PartitionedExhaustNetwork`) counts every pocket taken and every
one refused, by reason: slots full, rich (oxygen-free apart, with the rich
ones' mean equivalence ratio), lean, no port, invalid. It also counts, at a
junction with more than one outgoing duct, which branch a pocket leaves by.
`EngineLabAfterfireHarness` prints them over the overrun with the peak of live
pockets. Measured (journal 2026-12-04), the two limits are dormant:

- the 32 slots did not fill at a 70 % cut: at most 25 live, on a designed V16
  at the user's longest mixing time (200 ms). At 12 fired cycles a second a
  V8 fills them; under the front law the oldest unlit pocket then gives way
  to the new one, otherwise the new one is refused (`slots_full`);
- a pocket in a junction leaves by the junction's first outgoing duct
  (interface order), whatever the flow. No pocket has yet reached a splitting
  junction (the LS3's crossover, a designed Y, H or X), so the rule has never
  decided where a pocket burns. A flow-weighted, deterministic split is the
  fix if one ever does.

Most refusals were rich: the overrun charge left the cylinder at a mean
equivalence ratio of 2.5-7.6, over the 1.8 rich limit, because it was fuelled
for the retained charge (above). Since 2026-12-24 the refused ones, 5-15 %,
are the fired cycles' own leftovers.

### A dual clutch's upshift

It leaves every other firing unlit (`docs/simulation-model.md`, shift styles)
whether or not backfires are on, and its charges burn as pops do. An engine
that never set its pops gets the measured profile's ignition temperature,
mixing time and 3 ms front for it. On four cylinders the same two are cut, so
the cylinder that fires never finds a charge in its own primary: here a fired
cycle lights every pocket of its network (`igniteUnburnedPockets`,
`everywhere`), and none in a pipe it does not join. That is a shortcut for the
two gases meeting at the collector: the pockets it lights are 0.15-0.3 m down
a neighbour's primary, 3-5 ms old (journal 2026-12-27).
The 3-D view stands all the heat released in the pipes at the outlets, so it
drew a large flame at the tailpipe for charges burnt near the engine: with
backfires off, the gas field gives an upshift's burn as zero
(`GasFieldSnapshot::afterfireHeatReleaseKw`); `EngineState` keeps the figure.

## Physical conditions

A site burns only if all of the following hold:

1. fuel and oxygen coexist locally;
2. the local equivalence ratio is inside the flammability window;
3. the gas or the wall exceeds the ignition temperature;
4. this mixture stays active for the induction delay;
5. an established flame is not below the quench temperature.

Each cell and each junction has its own persistent induction and combustion
state. The reaction consumes the species conservatively and adds
`fuel_mass × LHV` to the energy. It publishes a bounded event holding the exact
node, the axial position, the energy, the duration, the density, the speed of
sound and the local area.

`induction_time_s` is the reference delay at the threshold, at the reference
pressure and at `phi=1`. Schema 8 integrates `dt/tau(T,p,phi)` with an
Arrhenius law whose coefficients are all exposed; schemas 1 to 7 migrate with
zero exponents and get exactly their flat duration back. The wall/gas origin of
the flame is stored at ignition; it is not reinterpreted after the reaction
itself has heated the gas.

The chemistry keeps its state as soon as a reaction strategy is authored,
including under load. That oxidises hydrocarbon traces as they travel instead
of accumulating sixty seconds of fuel and igniting that old inventory on
lift-off. This maintenance oxidation publishes neither afterfire telemetry nor
an acoustic source: both stay reserved for an active overrun afterfire or wet
rev limiter, and the loaded check just before lift-off measures zero acoustic
events.

## The acoustic source

The compact acoustic source is derived from the released heat. The total
pressure jump is:

```text
Delta p = (gamma - 1) × Qdot / (A × c)
```

The network then splits it between its two travelling characteristics; each
outgoing wave therefore receives `(gamma - 1) × Qdot / (2 × A × c)`. The signal
at the solver rate is reconstructed by the same LR8 anti-imaging filter as the
physical boundaries. A two-pole 25 Hz DC blocker only removes the quasi-steady
heat already carried by the mean flow.

The source is injected at the node and axial position of the reaction. There
is no "pop" oscillator, no sample, no imposed audio periodicity and no global
source placed at the outlet. A last-resort 1 MPa bound protects the linear
network; every sample that would reach it is counted, shown and invalidates
the validation harnesses. It sits above the ~0.8 MPa rise of an isochoric
stoichiometric explosion, so no physical burn reaches it. The old 100 kPa
bound clipped every lit slug (up to ~700 kW, a 320 kPa jump), cost a pop
3 dB and made the generic crack below eat into it: crack noise riding a
clipped pulse loses its positive half. Each voice keeps the power
`energy / duration` for the exact duration of the reaction step.

The reconstruction keeps nothing above ~3.8 kHz: the 1-D network does not
compute that band. `ReactionCrackSynthesiser` adds it to every reaction voice
(white noise high-passed at the crossover, a -6 dB/octave slope, an envelope
locked to the voice's jump: 0.1 ms attack, 0.5 ms release, at `defaultCrackRatio`
1.0 × that jump, uncalibrated). It fills the band of a compact source only:
a pocket's front gets none, its pops hold the recordings' 4-8 kHz without it.
`EngineLabAfterfireHarness --no-reaction-crack` renders the same trajectory
without it.

Compact is also wrong for a pocket's own length: a cut charge fills 0.1-1 m of
pipe, and an end hears the heat released along it over the time sound takes to
cross it. With the front law the source therefore carries the length the
burning pockets fill, `mass / (density × A)`, and its jump is averaged over
`length / c` (`ThermoacousticHeatReleaseSource::spreadPowerW`). On the CP3 that
took 10 dB off the pops' 4-8 kHz and 33 dB off the band above, the crack's
part included; the pops stay as strong below 1 kHz.

The acoustic lines steepen a wave by its own amplitude (`steepenedRead`, a
first-order simple-wave relation for the kilopascal blowdown waves). A
burning slug's pulse reaches 0.4-1x the ambient pressure, where that warp sits
at its clamp and reads the line at an age younger than where the pulse was
injected: 4-9 dB of a pop vanished, by where it burned, and the earlier
reading that the voices "add nothing to the peaks" came from that (journal
2026-10-25). While a reaction half-wave above Mach 0.03
(`reactionLinearMachThreshold`) rings in the network, every line reads
linearly for `reactionLinearHoldSeconds` (20 ms, re-armed by each such
source). Without backfires there is no reaction voice, so the default sound
is unchanged.

## Using it in the Audio workshop

The `Afterfire  (pops and bangs on overrun)` switch in the `Real-time mix`
group turns backfires on or off and applies at once, without `Apply live`. It
stays in sync with the box in the physics group, and returns to the live state
if it is refused (dyno run in progress). The wet limiter has its own box in the
physics group. Both are off whenever an engine is loaded.

The physics group exposes the pops a second, the overrun air, a pop's burn
time, the ignition temperature, the reaction time, the efficiency, the overrun
spark angle, the pocket mixing time and the overrun spark cut. On an engine that never authored an afterfire calibration (900 K,
10 ms, no pockets), turning backfires on installs the measured profile
(`MeasuredBackfireProfile`): 12 pops a second, a quarter of a charge of air, a
3 ms burn, 800 K, +10 deg, 40 ms pockets, and the schema 8 induction
correlation in place of a flat timer (0.5 ms and a 70 % cut stay behind the
pops a second and the burn time at zero). It also replaces the profile the
workshop installed before 2026-12-24, recognised by its exact values. Any
other authored calibration is kept. `Audible demo` installs the same profile with
the wet limiter and a 6 % cycle variation.

`Apply live` sends the calibration to the simulation thread through a mailbox.
It keeps engine speed, phase, gas inventories and wall temperatures, and is
refused during a dyno pull.

For a direct test:

1. select `Audio Physics Lab 689 Twin`;
2. turn `Afterfire` on (or `Audible demo`);
3. hold the engine above 3,000 rpm with more than 20 % throttle;
4. release completely.

The telemetry shows the strategy, the ECU blockers, the kW, the mg/s, the
number of reacting volumes and the lost events. Zero power is still a possible
physical result: cold line, mixture outside the window, strategy not armed.

`EngineLabAfterfireHarness --backfires` measures what the switches do, on the
engine's own calibration, `--workshop-profile` on the profile they install.
`--pop-rate HZ`, `--overrun-air SHARE`, `--burn-ms MS`, `--late-spark DEG`,
`--pocket-mix-ms MS` and `--spark-cut SHARE` change one factor, and a value outside the engine's limits
is refused by name. `scripts/pop_metrics.py` counts pops in the render the
same way as in a recording (`--threshold-db 12` for the figures above).

The 2026-08 write-ups of the schema 8 induction and of the discrete-slug level
correction are in the docs archive (git tag `archive/docs-2026-09`):
`afterfire-induction-implementation-2026-08-22.md` and
`audio-level-afterfire-correction-2026-08-23.md`.
