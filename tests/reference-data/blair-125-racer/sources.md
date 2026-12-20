# Blair's 125 cm³ racing engine, pipe "A2": reference data

Nothing here comes from the simulator. Every number is read from the source
below and says how it was read. What the source does not give is listed at
the end as missing, not guessed. The source is a paid book: it is cited by
section, page and figure, and is not kept in this repository.

## Source

| Key | Document | What it gives |
| --- | --- | --- |
| GPB | G. P. Blair, *Design and Simulation of Two-Stroke Engines*, SAE R-161 (1996) | Sec. 5.5.2 pp. 394-402: the engine, its pipe, its measured power, bmep, delivery ratio, trapping and charging efficiency, pipe temperature and exhaust pressure (Figs. 5.28-5.33). Sec. 6.1.2 Table 6.2: its specific time areas. App. A2.3 Figs. A2.4-A2.7: its exhaust port's measured discharge coefficients. Sec. 3.3.1-3.3.3 and Fig. 3.16: the YAM14 scavenging curve Blair's simulation of it used. |

Blair's engine is the one Cartwright describes (Blair's ref. 4.35), with the
pipe Cartwright calls "A2". Cartwright's paper was not consulted.

## Engine (GPB pp. 394-395)

- Bore 56 mm, stroke 50.6 mm, rod 110 mm; 125 cm³. Trapped compression
  ratio 9, crankcase compression ratio 1.35. Liquid cooled.
- Exhaust opens 81° ATDC; "irregular" port, 40 mm effective width, widening
  to 53 mm over its top ~10 mm, then parallel at 40 mm down to BDC.
- An exhaust control valve: fully lowered it closes the port at about 95°
  BTDC; fully lifted by 9,500 rpm; its position at 8,800 rpm is not known
  (Blair did not simulate that speed, p. 396).
- Six "regular" transfers opening 115° ATDC, 80.4 mm total effective
  width, 1.0 mm corner radii.
- Induction: a 38 mm slide carburettor with no venturi; a reed into the
  crankcase, six glass-fibre petals 38 × 22.7 × 0.42 mm, reed ports 32 ×
  19.6 mm with 1.0 mm radii starting 4 mm from the clamp, block half-angle
  23.5°, a tip stop about 13 mm above the reed.
- Pipe (Fig. 5.7 nomenclature): L1-L7 = 83, 189, 209, 65, 78, 205, 250 mm;
  d1-d7 = 37.5, 48.5, 100, 116, 116, 21, 21 mm. Blair modelled the first
  83 mm as a parallel 37.5 mm duct and says the real duct does not resemble
  that (p. 398).
- Blair's simulation inputs, not measurements: wall temperatures (cylinder
  200 °C, crankcase 80, inlet 30, transfer 100, exhaust 350); Vibe burn,
  delay 12°, duration 41°, a 5.25, m 1.25, Cburn 0.85; aviation gasoline at
  AFR 11.5; spark 20° BTDC to 11,500 rpm, linearly to 14° at 12,300 rpm (the
  engine's measured curve); scavenging "YAM14" (Fig. 3.16), assumed because
  this cylinder was never scavenge-tested (p. 395).

## Measured performance — `measured.csv`

- Read by eye from Figs. 5.28 (power, bmep), 5.29 (delivery ratio, trapping
  and charging efficiency) and 5.30 (mean gas temperature at the pipe's
  mid-section, thermocouple), the "measured" curves only, at their plotted
  points. Reading error: **± 0.5 kW, ± 0.2 bar, ± 0.02 on the ratios,
  ± 10 °C**.
- The 8,800 rpm row is measured with the exhaust valve at an unknown
  position; it is kept in `measured.csv` but not in `comparison-points.csv`.
- Not stated: the dyno, the correction standard, the ambient conditions; how
  delivery ratio and trapping efficiency were measured.

## Measured exhaust pressure (Fig. 5.32, 11,740 rpm)

The transducer is 100 mm from the exhaust port's plane. Pressure ratio
(absolute over ambient) of the measured trace, read ± 0.05 and ± 3°:

| Event | Crank angle, ° ATDC | Pressure ratio |
| --- | --- | --- |
| Exhaust opens | 81 | 1.45 |
| Blowdown peak | ~112 | 1.97 |
| Suction minimum | ~178 | 0.40 |
| Plugging peak | ~247 | 2.00 |
| Exhaust closes | 279 | 1.55 |
| Next minimum | ~315 | 0.60 |

## How this data may be used

A comparison target only. No model parameter may be fitted to it. In the
engine file every value without a source here is set as the X30 reference
engine sets it (the file's header lists them), so a gap between the two
engines' agreement with their measurements can be traced to a sourced
difference.

## Missing

- The exhaust port's 10 mm, 53 mm-wide top (the model's windows all reach
  BDC); its corner radii.
- The real geometry of the first 83 mm (above).
- The transfer ducts' geometry, the crankcase volume beyond the 1.35 ratio,
  the reed petals' modulus, damping and Cd, the inlet tract length.
- The test conditions (above), the fuel's real lambda at the engine.
