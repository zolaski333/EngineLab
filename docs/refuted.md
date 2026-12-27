# Refuted — do not propose again without new evidence

What was measured and refuted, so nobody repeats it. Read it before
proposing any physics, sound or performance change; a refutation is worth an
improvement, so each new one goes here (`.claude/CLAUDE.md` points to this
page). Each measurement is in [the journal](journal.md) or the docs archive
(tag `archive/docs-2026-09`).

- **Exhaust**: the "unified duct" rewrite (the 300 mm mesh carries the audible
  geometry, 12-14 dB); CFL 0.9; MUSCL-Hancock; third-order faces; one-sided open
  ends; deepening the muffler's single chamber (16 dB notch on the EJ25
  fundamental); the exhaust valve's flow as a four-valve superbike's missing
  power (Cd 0.90 and plateau 1.5 give the designed CBR +3 %), or as the
  turbos' high-speed pumping (plateau 0.65: at most +0.8 %; the fitted
  turbine area is what sets it, journal 2026-11-15); the outlet's edge
  loss, decay along the pipe or the coupling cadence as the BSA A50's
  radiated deficit; an outlet scaling its reflected pressure by
  (1-M)/(1+M), the no-Kutta limit (measured pipes follow Munt with a Kutta
  condition, |R| -> 1; journal 2026-11-16).
- **Soft rev limiter**: a cut on each cylinder's own cycle parity alone, with
  anti-lag's golden-ratio stagger or in the firing order: the hard limiter's
  cuts fall where they fall and nothing makes up for them. The cut must be
  owed to the cylinder behind the mean (journal 2026-12-23, A13).
- **Performance**: fork-join per cylinder with woken threads (the resident pool
  runs the pass since 2026-10-20); AVX/AVX2 (dependent-division latency); a
  telemetry cache for listening; state-variable valve-flow reconstruction
  against clicks; whole-project LTO (bit-identical, within noise); `/MP2` on
  the JUCE project in CI (C1060 beside the app's LTCG link); using the
  half-reserve at 4 processors (3 workers drop audio, 2 cost the 2JZ);
  coarse closed-valve steps (x1.05, a sound
  source); a 150 mm four-stroke exhaust mesh against the idle's outlet air
  (Hayabusa, CP4, 13B, 2JZ fall under 1.0); a rotary's crank step at 3 deg, its face's 2 deg of 720 (13B
  torque +1.45 % mean, +4.6 % at 4,000 rpm against 1.5 deg; 2 deg +0.34 %);
  local time stepping of the exhaust network (subcycling with refluxing:
  conservative and passive, but the frame gains -2 to +10 %, the 25 mm
  RD350 stays at 0.55 real time, and torque moves 0.5-3.3 % on four-strokes,
  22 % on the RD350; journal 2026-12-04); storing the audio callback's
  per-sample scratch, the structural frame and the modes' participation
  inside their objects (an inline array up to the old 8 / 32 caps) to win
  back the ~6 % the engine-sized buffers cost the callback: the gap stayed
  (+1.8 points against +1.6, journal 2026-12-19).
- **Two-stroke**: a 50 mm mesh; coupling the exhaust every substep beyond
  BDC-to-transfer-close, a characteristic valve, finer transfer coupling (none
  of them real time); un-gating exhaust oxidation before scavenging is right
  (torque 41.2@9751 -> 36.5@7248 and egt *down*: a 25-55 % short-circuit burnt
  at the port mouth returns oxygen-free gas, so trapping rises while torque
  falls); lengthening the pipe (Blair's 500 m/s and the designer's tuned length
  are right; x1.300 is +33 % overpowered, and the curve's TWO humps are both
  the pipe's -- they move as 1/L, so the trough between them is the chamber's
  wave structure, not scavenging); the carburettor's extra roughness as its
  pilot, its richness or mixture noise (at equal lambda it is fuelling the
  crankcase); a transit-vs-window scavenging race (monotonic in rpm by
  construction); a scavenging bias from ONE pressure sample at port opening (a
  hunting limit cycle over 4,500-6,250 rpm: integrate the front); "the trapped
  residual is too low" (a unit error); "the pipe gas is too hot" (418-553 C,
  under a real pipe); the designer's redline from real piston speeds (road
  14.8, sport 17.8 m/s: torque falls as the pipe follows the rpm). A holding band locked to crank speed is
  first a frame-rate alias: `DynoSweepHarness --frame-hz` moves it. A
  multi-cylinder two-stroke below N x its single is not an aggregation error
  until its pipes are checked identical (a V3's -4 to -6 % was its three
  different pipes, journal 2026-11-25). The X30's deficit as the scavenging
  law, its port timing or its carburettor (Blair's racer reproduced within
  3 % at high precision; the X30's modelled silencer halves it, journal
  2026-12-05); Blair's YAM14 curve as a power gain at DR ~1 (<= 1.5 %).
- **Intake**: four inertance formulations (unstable or out of phase); the charge
  bias as the MUSCL limiter, the finite plenum, wall heat or valve linearisation
  (it was the valve nozzle boundary, Courant-dependent); front-loaded or
  trajectory-resolved forward delivery; individual throttles as a small 0-D cell
  per cylinder (-30 % WOT torque at 6,500 rpm, orifice dump loss: the plate
  belongs inside the 1-D runner); the plenum's inlet area as the in-runner
  plates' WOT loss (it was the orifice damping the ram wave, journal
  2026-11-22); Mazda's published 13B port areas as its
  high-rpm gap (+0.4 % at 8,500), or its VDI (no fixed runner passes +1.6 %).
  A generic full-load filling deficit (journal 2026-10-30: VE 1.07-1.13
  implied for the K20 at 7,000 rpm, the model 1.00): it was inferred from
  the constant-gamma gas's BSFC of 209-233 g/kWh. Under today's gas the
  model burns 248-289 g/kWh at the makers' points and, holding its own
  efficiency, pumping and friction, the makers' torque at their rating air
  (99 kPa dry, 25 C) needs a delivered VE 0-5 % above the model's (LS3,
  Hayabusa, CP2, CP3, CP4); the K20A's 10 % is its unsourced cam phaser
  map, not the gas exchange. The intake port plateau at 0.65 moves the
  others 0-2 %; the WOT residual (1.5-4.9 %) leaves no room (journal
  2026-12-06).
- **Backfire** (journal 2026-10-24/25): "1-D cannot carry a front" (it rises in
  0.2-0.8 ms); "the heat is too slow to become a wave"; the EVO timing as
  what silences a pop (the 100 kPa source bound did clip it: now 1 MPa); slugs collecting in the muffler (phi
  0.03, <= 50 J). With a late spark every cycle burns its own charge, at
  100 % duty, whatever the variant: pockets at the unburnt zone's temperature
  or born lit, a 950-1,100 K ignition, slower autoignition, a carried flame, a
  0.10 or temperature-dependent lean limit, a 50 mm mesh, burn COV, a hot wall,
  flame contact between cells or pockets. Misfires give no pop with 10 ms
  pocket mixing. "The voices add nothing" and "a pop needs ~220 J in 1 ms"
  were the lines' amplitude warp deleting 4-9 dB of each pop (fixed).
  2026-12-24: a 950-1,000 K ignition on top of the front law (same pops as at
  800 K); keeping only an unlit pocket's own cell out of the cells' reaction
  (the fuel spread next door still burns, 97 % duty: the cells must not react
  at all); fewer fired cycles alone (12 a second, still 98 % duty); a 5 ms
  burn (duller than the recordings above 500 Hz on the 2JZ and LS3).
  2026-12-25, to make the pops less equal: a burning pocket lighting those it
  touches (only the flat-six gains, the LS3's peak goes 0.47 -> 0.71), 100 ms
  mixing or 20 fired cycles a second on top of it (the CP3 stays at 3 dB, as
  one of three recordings does).
  The 32 pocket slots or a junction sending every pocket down its first
  branch as what loses pops (journal 2026-12-04): the slots peak at 25 on a
  V16 at 200 ms mixing (a 70 % cut; they fill at 12 fired cycles a second),
  and no pocket has reached a splitting junction.
- **Combustion and fuel**: closing cyclic variability through dilution (it
  exists, 1.7-12.9 %); continuous fuel below ~45 % of demand (below the lean
  limit, packets burn); crediting port vapour to the port-injection pulse (a
  stationary reservoir, delivered/demanded 0.47-0.77: 8 DFCO-recovery variants
  fail, 5 more trade the lean first cycle for rich or misfires); seeding the
  high-load correction cell from the idle cell (saves a start at 4 s but stalls
  10 engines of 14 after 25 s of idle) and an asynchronous pulse on tip-in;
  Woschni's combustion term on spark engines ALONE against the
  over-efficiency (BSFC +2-7 %, EGT down, 13B -15 %; journal 2026-10-30:
  it was kept on four-stroke pistons once completeness rose to NACA's 0.97,
  journal 2026-11-28); the gas's heat capacities as the over-efficiency
  (within 0.3 point of Cantera; the gas lacks dissociation); a 3 s
  post-resume lambda-learning hold against the flat-6's early-blip dip (LS3,
  Big Twin, 13B fall under their gates); Poulos-Heywood's S_L dilution as a
  multiplier on the whole turbulent flame speed (2JZ power -18.7 % against
  its maker; journal 2026-11-14). As S_L^(2/3) on the turbulent part (Hires
  et al., SAE 780232) it holds full load; kept with four idles given more
  air and the built-in engines 12 mm2 a litre (journal 2026-11-27).
  The spark ignition delay's level (0.35 ms at 700 K, 1 atm) and its
  temperature and pressure exponents as a petrol-efficiency lever, or to be
  replaced from the literature (journal 2026-12-05): no source gives a dead
  time to transplant (Heywood 9.2.3 counts none; his eq. 9.51 has no
  constant; Keck's laminar-to-turbulent time, ~2 ms here, is a kernel
  model, not a delay; Quader's level is a quiescent CFR's); the model's
  spark-to-10 % (13-22 deg at full load) sits at or under fig. 9-17's
  engine; and the delay acts as a spark offset on the authored maps (x0 is
  ~2 deg of advance): x0 / x2 moves full-load BSFC -1.8..+1.3 % /
  -1.0..+3.4 % (K20A, 2JZ), part load to 5,000 rpm -4.8..+1.6 % /
  -0.7..+6.0 % (the 2JZ's CA50 sits 22-27 deg ATDC). Nor does Quader explain
  the RC8's lean BSFC: his lean delay is LONGER than the model's was.
  The RC8's lean BSFC as a combustion gap at all (journal 2026-12-05,
  S19): at lambda 1.4 and 3.5 bar its own map sparks at 10 deg BTDC
  (215-312 g/kWh, CA50 24-32 ATDC); at the best knock-free spark it reads
  196-215 g/kWh at 2,000-6,000 rpm, and what is left at 8,000-9,000 is
  pumping through the owner's turbine (5-7 % of the fuel) and friction.
  The model's lean ISFC gain at MBT, lambda 1.4 over 1.0 (0.95-0.97, K20A
  and RC8), is Quader SAE 760760 fig. 14's (about 0.96 at phi 0.7); no
  misfire or partial burn at 1.4 (completeness 0.96-0.97), so the lean
  misfire knee is not involved either.
- **Knock** (journal 2026-10-13, -22): end gas at the MEAN temperature, or at
  constant cv (1,000-1,200 K); proportional or integral control; Kalghatgi's
  octane index (boost gains 1-3 octane); an ECU boost cut on knock (I5 363
  N.m); the I5 at 2.1 bar; Douaud-Eyzat's prefactor at x1.5 under the
  thermally perfect gas (NA maps reach their limit, 2JZ/EJ25 makers' points
  -4 %; journal 2026-11-03). Douaud-Eyzat over-predicting knock under high
  boost: as used (x2, from the spark) its delay at 118-250 bar is 1.4-2.7x
  Hoepke's and 2.5-2.8x McKenzie-Cheng's (journal 2026-11-14); a weaker
  pressure exponent has no consensus (1.34, 1.73, 2.37 in three sources).
- **Turbocharger** (journal 2026-12-05): a speed-dependent turbine flow
  and an efficiency curve against U/C, within the book's error rather than
  refuted by a run: Watson & Janota find one self-supporting speed line
  usually adequate (15.10.2) and the quasi-steady error under 5 % (15.10.1),
  and no catalogue turbo authors the turbine tip diameter U/C needs. Pulse
  efficiency: mass-averaged it stays 65-70 % against a 70 % peak (4.6.2), so
  the constant 0.70 is not the ~50 % time average. Unequal units sized to
  each bank's gas share do not balance a 2 + 6 V8 (the small one overspeeds). The I5's 7,012 rpm
  anti-lag lift as anti-lag's (journal 2026-12-20): held off by its heat
  limit at the lift, it is the plain lift, 7,044 rpm unarmed.
- **3-D drawing** (journal 2026-12-12): spreading a splitter's branches by
  the widest body downstream against an H's silencers running through each
  other (I4 H unchanged, one designed scene implausible, +2 bends).
- **Anti-lag** (journal 2026-12-13): its exhaust limit on the raw gas of
  the cell before the turbine face instead of the 0.5 s probe. The cell
  swings 230-1,700 C pulse to pulse (2JZ, I5, EJ25 lifted at 5,000 rpm),
  over 1,050 C half the time anti-lag works, so a raw limit chatters at the
  frame rate; the probe's lift mean is the cell's within 2-4 % (2JZ 1,030
  for 1,055 C). Its turbine work was already the cells' (the network's
  turbine faces), not a lumped temperature.
- **Launch control by retard** (journal 2026-12-27): every firing kept: the
  plate stands at 5-11 %, a turbo stays slow, the I5 8 dB under its cuts. A
  fixed share of cut firings: it hunts (spread 119 rpm at 70 % on the I5).
- **A louder dual-clutch upshift** (journal 2026-12-27): 25-50 % of the
  firings unlit and burning in the exhaust as launch control's do, slowly: no
  louder on the K20 or the 2JZ (the I5's cuts were out of turn: void). What
  a real one does is lose every other firing, in turn, now the default. Nor
  does a realistic slow burn after TDC, still alight at exhaust opening
  (+0.1..0.3 dB): the flame law needs it for itself, not for this sound.
- **Breathing**: the Big Twin's 3,500 rpm VE hump (+5.7 % of its +15.1 %)
  as its runner, primaries, intake closing or silencer (journal 2026-12-20:
  each x1.3 or -10 deg moves the peak at most 250 rpm, not as 1/L).
- **Pass-by**: the retarded time's constant speed as an error on an
  accelerating run (under 3 cents, 23 ms; journal 2026-11-24).
- **The other simulator's ingredients, one at a time** (journal 2026-10-13/14):
  output stage, pressure-release outlet, valve-area noise, mild room IR -- none
  kept (blind listening or measurement). Its fine mesh is not shown to matter.

