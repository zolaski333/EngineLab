#pragma once
// Every feature that is off on a new engine (the owner's standing rule: every
// new feature ships off), in one place: the app's "Features off by default"
// window reads it, and `EngineLab.OffByDefaultFeatures` fails when an engine
// file gains an off-by-default switch that is not listed here.
//
// Costs are quoted from docs/journal.md (or docs/refuted.md) with the entry's
// date; "not measured" means no entry measures it. Harness-only flags
// (`--accuracy`, `--exhaust-cell-mm`...) are not features of the app and are
// not listed.

#include <array>
#include <cstdint>
#include <string_view>

namespace enginelab {

/** Where a feature's switch lives. */
enum class FeatureSwitch : std::uint8_t {
    /** A key of the engine file (`engine.*`), saved with the engine. */
    engineFile,
    /** A scalar of the engine's ECU tables (`ecu_calibration`). */
    ecuTable,
    /** A setting of the app (the view, the mixer), not saved in the engine. */
    appSetting,
};

struct OffByDefaultFeature final {
    std::string_view name;
    /** One line: what it does when on. */
    std::string_view description;
    /** Where, in the app, it is turned on. */
    std::string_view whereOn;
    /** Its known cost in real time and sound, as measured. */
    std::string_view cost;
    /** The measurement's place: "journal 2026-12-05", "not measured". */
    std::string_view costSource;
    FeatureSwitch kind;
    /** Its switch: engine-file key paths (`[]` for every element of an
     *  array, a block's own path when the block is written only once it is
     *  fitted), an ECU key, or the app setting's name. Unused slots empty. */
    std::array<std::string_view, 8> keys;
};

inline constexpr std::array offByDefaultFeatures {
    // ---- Engine file: four-strokes and every engine ----
    OffByDefaultFeature {
        "Individual throttles",
        "A throttle plate in each runner instead of one body for the engine.",
        "Design > Equipment > THROTTLES (one per cylinder), or New engine > Throttles",
        "Designed I4s run 1.47-1.75 x real time against 1.70-2.00 with one body; WOT torque within 0.3 % "
        "(CP2/CP4 copies), -1.5 to +4.3 % (designed I4s).",
        "journal 2026-11-22", FeatureSwitch::engineFile,
        { "engine.intake.individual_throttles", "engine.intake_paths[].geometry.individual_throttles", "" } },
    OffByDefaultFeature {
        "VTEC (switched cam profile)",
        "A second, higher cam profile that the ECU engages above a speed and a throttle.",
        "Design > Equipment > VTEC, Tune > ECU tuner (FIT VTEC CAMS), or the valve inspector",
        "Default tables byte-identical (drive pulls and WAVs); the sound and torque of a VTEC setting "
        "not measured (owner: not wanted).",
        "journal 2026-11-11", FeatureSwitch::engineFile,
        { "engine.camshafts.variable_profile_enabled", "engine.banks[].camshafts.variable_profile_enabled", "" } },
    OffByDefaultFeature {
        "Cam phaser",
        "Turns the intake and exhaust cams ahead or behind with speed and load.",
        "The camshaft's inspector in the 3-D view: CAM PHASER",
        "Not measured: a field writes nothing until moved.",
        "journal 2026-11-24", FeatureSwitch::engineFile,
        { "engine.camshafts.continuous_control.enabled", "engine.banks[].camshafts.continuous_control.enabled",
          "" } },
    OffByDefaultFeature {
        "Compressor surge",
        "Resolves the duct between wheel and throttle (Greitzer): a shut throttle with no blow-off valve surges.",
        "The turbocharger's inspector in the 3-D view: Surge (flutter)",
        "Off is bit-identical; on, held boost and torque unchanged (433.7 against 434.1 N.m); the reversal is in "
        "the physics but not audible (turbo stem -67 dB under a -35 dB master). Real time not measured.",
        "journal 2026-10-29", FeatureSwitch::engineFile,
        { "engine.forced_induction.compressor_surge", "", "" } },
    OffByDefaultFeature {
        "Radial turbine flow",
        "The turbine's gas through a nozzle ring and a rotor in series (Watson & Janota).",
        "The turbocharger's inspector in the 3-D view: Radial turbine flow",
        "Real time -5 to -7 % (2JZ 1.58 -> 1.50, EJ25 1.755 -> 1.63); held torque -0.0 to -0.8 %, spool faster "
        "(2JZ t90 at 2,000 rpm 6.25 -> 5.14 s). No A/B listening.",
        "journal 2026-12-05", FeatureSwitch::engineFile,
        { "engine.forced_induction.turbine_nozzle_and_rotor", "", "" } },
    OffByDefaultFeature {
        "Intercooler",
        "A charge-air cooler that removes a share of the compressor's temperature rise.",
        "The turbocharger's inspector in the 3-D view: Intercooler (%)",
        "At 70 % the catalogue's petrol turbos make 19-29 % more torque, above their makers' figures; real time "
        "not measured.",
        "journal 2026-10-15", FeatureSwitch::engineFile,
        { "engine.forced_induction.intercooler_effectiveness", "", "" } },
    OffByDefaultFeature {
        "Nitrous kit",
        "A nozzle behind the throttle, a bottle, an arming switch and a push button; wet or dry.",
        "Design > Equipment > NITROUS, or Tune > Fuel",
        "Without a kit bit-identical; a 100 hp shot gives about 77 hp (K20 wet +77.3, LS3 dry +75.6). Real time "
        "and sound not measured.",
        "journal 2026-11-12", FeatureSwitch::engineFile,
        { "engine.nitrous", "", "" } },
    OffByDefaultFeature {
        "Active exhaust valve",
        "A butterfly at a pipe's inlet (a silencer bypass), shut, open or automatic.",
        "Design > Exhaust designer (Valve part, bypass with a valve), Design > Equipment, the Drive panel",
        "Open is bit-identical to the same exhaust without it; shut, the K20A's back pressure equals stock "
        "within 0.05 kPa. Real time and the sound open against shut not measured.",
        "journal 2026-11-12, 2026-11-14", FeatureSwitch::engineFile,
        { "engine.exhaust_valve", "engine.exhaust_paths[].graph.components[].inlet_valve", "" } },
    OffByDefaultFeature {
        "Engine brake",
        "A compression-release brake: an extra exhaust lift near top dead centre brakes the shaft.",
        "Design > Equipment > ENGINE BRAKE (four-strokes; New engine fits it to a truck)",
        "235 kW of drag on a 12.8 L six at 2,100 rpm (0.57 x a Jacobs brake); the truck runs 1.66-1.77 x real "
        "time (the brake not separated). Sound not measured.",
        "journal 2026-11-09", FeatureSwitch::engineFile,
        { "engine.engine_brake", "", "" } },
    OffByDefaultFeature {
        "Afterfire (pops and bangs)",
        "On overrun, a held throttle and a few fired cycles a second light the unburnt charges in the exhaust.",
        "Listen > Audio workshop > Afterfire (also AUDIO PHYSICS); off whenever an engine is loaded",
        "Pops 10-14 dB over the engine on twelve engines; the overrun's physics step at 48-66 % of its budget on "
        "the four measured, within 3 points of the former map's. Refuted variants in docs/refuted.md (Backfire).",
        "journal 2026-12-24", FeatureSwitch::engineFile,
        { "engine.exhaust_afterfire.enabled", "engine.exhaust_afterfire.overrun_firing_rate_hz",
          "engine.exhaust_afterfire.overrun_air_charge", "engine.exhaust_afterfire.burn_duration_s" } },
    OffByDefaultFeature {
        "Spark-cut limiter, fuel kept",
        "The rev limiter cuts the spark but keeps injecting: the unburnt charge reaches the exhaust.",
        "Listen > Audio workshop > AUDIO PHYSICS (Spark-cut limiter / fuel kept); off whenever an engine is "
        "loaded",
        "Held on it, the K20A and the LS3 burn over 1 kW for 23-24 % of the time, peaks 0.42 and 0.53 of full "
        "scale. Real time on it not measured.",
        "journal 2026-12-24", FeatureSwitch::engineFile,
        { "engine.ignition.limiter_keeps_fuel", "", "" } },
    OffByDefaultFeature {
        "Cycle-to-cycle variation",
        "A random spread of each cycle's burn rate, so pressure, exhaust and sound vary cycle to cycle.",
        "Listen > Audio workshop > AUDIO PHYSICS (Cycle variation (COV))",
        "Zero is an exact bypass (the generator does not advance, docs/combustion-variability.md); its cost in "
        "real time and sound not measured.",
        "not measured", FeatureSwitch::engineFile,
        { "engine.combustion_calibration.cycle_variation_cov", "", "" } },
    OffByDefaultFeature {
        "Tyre grip limit",
        "The driven tyres may break traction and spin, with load transfer.",
        "Design > Vehicle: Tyres can spin (grip limit)",
        "Not measured; without it the CP3, CP4 and Hayabusa accelerate quicker than published.",
        "journal 2026-10-15", FeatureSwitch::engineFile,
        { "engine.vehicle.tyre_grip_limit_enabled", "", "" } },
    OffByDefaultFeature {
        "Automatic gearbox",
        "The gearbox chooses the gear from the pedal; switchable while driving.",
        "The Drive panel: Automatic (or its key)",
        "Shift points measured (2JZ 4,601-4,768 rpm at 60 % pedal); real time and sound not measured.",
        "journal 2026-10-15", FeatureSwitch::engineFile,
        { "engine.transmission.automatic_shifting", "", "" } },
    // ---- Engine file: two-strokes ----
    OffByDefaultFeature {
        "Reed petals (two-stroke)",
        "The reed as petals with mass, stiffness and backflow instead of a perfect check valve.",
        "New engine (two-stroke): reed petal count",
        "Real time 1.51 without, 1.67 with (inside the spread); an illustrative pair -3.8 to -13.6 % torque on "
        "the RD350.",
        "journal 2026-11-25", FeatureSwitch::engineFile,
        { "engine.two_stroke.reed", "", "" } },
    OffByDefaultFeature {
        "Inlet tract (two-stroke)",
        "A 1-D duct from the bellmouth to the reed, carburettor slide included.",
        "New engine (two-stroke): inlet tract length",
        "Real time 1.74 -> 1.09 at 8,000 rpm, 2.61 -> 1.45 at 4,000 (about 2.4 us a network advance); "
        "+10.5 to +19 % torque from 4,000 rpm on an illustrative tract.",
        "journal 2026-11-25", FeatureSwitch::engineFile,
        { "engine.two_stroke.inlet_tract", "", "" } },
    OffByDefaultFeature {
        "Port windows (two-stroke)",
        "Each port window its own angle, width, corner radii and discharge coefficient or map.",
        "New engine (two-stroke): port corner radius; the port's editor in the 3-D view",
        "One sharp window per group is bit-identical to the rectangles; real time not measured on its own.",
        "journal 2026-11-25", FeatureSwitch::engineFile,
        { "engine.two_stroke.exhaust_windows", "engine.two_stroke.transfer_windows", "" } },
    OffByDefaultFeature {
        "Transfer ducts (two-stroke)",
        "Each transfer duct its own 1-D pipe from the crankcase to its windows.",
        "New engine (two-stroke): transfer duct count",
        "Real time 1.684 (one window each) -> 1.534 with two ducts at 8,000 rpm.",
        "journal 2026-11-25", FeatureSwitch::engineFile,
        { "engine.two_stroke.transfer_ducts", "", "" } },
    OffByDefaultFeature {
        "Measured scavenging curve (two-stroke)",
        "The exhaust port's purity follows a measured SE-SR curve instead of the loop race.",
        "The engine file only (`two_stroke.scavenge_curve`); no editor in the app",
        "Not measured: no free single-cycle rig data with its geometry.",
        "journal 2026-11-25", FeatureSwitch::engineFile,
        { "engine.two_stroke.scavenge_curve", "", "" } },
    OffByDefaultFeature {
        "Power valve (two-stroke)",
        "A blade in the exhaust port's roof that lowers it at low speed and lifts with the speed.",
        "New engine fits one to sport designs; the exhaust port's editor in the 3-D view",
        "+18 to +47 % torque from 3,000 to 5,750 rpm on a designed twin, within 1 % from 7,250; real time and "
        "sound not measured.",
        "journal 2026-10-23", FeatureSwitch::engineFile,
        { "engine.two_stroke.power_valve_closed_exhaust_port_open_deg",
          "engine.two_stroke.exhaust_windows[].power_valve", "" } },
    // ---- ECU tables ----
    OffByDefaultFeature {
        "Launch control",
        "Standing in gear with the throttle past half, the engine is held at the launch speed until the car rolls, "
        "by the limiter's cuts or by a late spark; a gearbox without a clutch pedal launches off the brake.",
        "Design > Equipment > LAUNCH CONTROL, or Tune > ECU tuner > Limits",
        "By its cuts, holds the K20's staging at 4,057 rpm for a 4,000 limit; by a late spark, within 1 % on 13 "
        "engines. By a late spark a step costs the 2JZ 0.65 of real time at 3,500 rpm, 0.48 by its cuts.",
        "journal 2026-11-13 and 2026-12-27", FeatureSwitch::ecuTable,
        { "limits.launch_rpm", "limits.launch_type", "" } },
    OffByDefaultFeature {
        "Overboost cut",
        "The fuel is cut while the boost runs this far past its target.",
        "Tune > ECU tuner > Limits (40 kPa suggested)",
        "Refuted as a default: on at 40 kPa it cut the 2JZ's dyno spool-up for 1.05 s (+3 % at 3,000 rpm).",
        "journal 2026-11-11", FeatureSwitch::ecuTable,
        { "limits.overboost_kpa", "", "" } },
    OffByDefaultFeature {
        "Anti-lag",
        "Throttle held open, late spark and a spark cut on a lift, to keep the turbo spinning.",
        "Design > Equipment > ANTI-LAG, or Tune > ECU tuner > Anti-lag",
        "Off is bit-identical; armed, the 2JZ's shaft holds 91 % of its speed (53 % disarmed) and 21 % of the "
        "fuel burns before the turbine. Real time and the bangs' sound not measured.",
        "journal 2026-11-12, 2026-11-14", FeatureSwitch::ecuTable,
        { "antilag.enabled", "", "" } },
    OffByDefaultFeature {
        "Sequential twin turbochargers",
        "Two turbos where the second joins above a speed and a boost share, with valves and hysteresis.",
        "Design > New engine > Turbochargers: 2, sequential, or the turbocharger's inspector",
        "Off is byte-identical; a designed I6 3.0 L: +20 % torque at 2,000 rpm, a -14 % dip at the switch "
        "(-10 % with pre-spool); real time 1.488 against 1.482 parallel. Sound not measured.",
        "journal 2026-12-13", FeatureSwitch::engineFile,
        { "engine.forced_induction.sequential", "engine.forced_induction.sequential_switch_rpm",
          "engine.forced_induction.sequential_switch_boost_share", "engine.forced_induction.sequential_hysteresis_rpm",
          "engine.forced_induction.sequential_return_boost_share", "engine.forced_induction.sequential_pre_spool_rpm",
          "engine.forced_induction.sequential_pre_spool_area_share", "engine.forced_induction.sequential_valve_s" } },
    OffByDefaultFeature {
        "Fine outlet mesh",
        "Cuts the last 300 mm before each exhaust outlet into the network's finest cells.",
        "Design > Exhaust designer: Fine outlet mesh, or an engine file's solver block",
        "Off is byte-identical; on, catalogue idles within 1 rpm, full-load torque 0.08-3.4 % (sport 125 up to "
        "-8 %), the sport 125's real time 2.17 -> 1.54, idle bands up to -9.5 dB.",
        "journal 2026-12-19", FeatureSwitch::engineFile,
        { "engine.solver.exhaust_outlet_refinement_mm", "", "" } },
    OffByDefaultFeature {
        "Throttle opening and closing time",
        "The plate's own opening and closing lags (time constants, or instant) instead of 0.1 s both ways.",
        "Design > Equipment > THROTTLES: Own lags or Instant, or an engine file's intake block",
        "Off is byte-identical (dyno, idles, 24 WAVs). On, an unloaded lift from 5,000 rpm at full boost peaks "
        "I5 7,044 -> 6,319 (0.05 s) -> 4,999 rpm (instant), 2JZ 6,504 -> 5,963 -> 5,024. Real time not measured.",
        "journal 2026-12-21", FeatureSwitch::engineFile,
        { "engine.intake.throttle_closing_time_constant_s",
          "engine.intake.throttle_opening_time_constant_s", "" } },
    // ---- App settings ----
    OffByDefaultFeature {
        "Listening room",
        "Your own room's impulse response (a WAV) applied after the radiation, as the last stage of the sound.",
        "More > Listening room",
        "Off is byte-identical; on, the K20A and LS3 hold real time, the audio callback about 4 points "
        "dearer (8-15 on its slowest blocks); responses cut to 3 s.",
        "journal 2026-12-20", FeatureSwitch::appSetting,
        { "listeningRoom", "", "" } },
    OffByDefaultFeature {
        "Fine exhaust waves",
        "Remeshes the running exhaust from 360 to 180 mm cells (four-strokes only).",
        "The 3-D view's settings: Exhaust waves > Fine",
        "13-20 % less real-time headroom; torque within 0.6 % (LS3 625.94 against 629.19 N.m).",
        "journal 2026-10-05", FeatureSwitch::appSetting,
        { "fineExhaustWaves", "", "" } },
    OffByDefaultFeature {
        "Pressure waves",
        "Colours the 3-D view's pipes by their pulsation strength or live pulses.",
        "The 3-D view's settings: Pressure waves",
        "Drawing only; the gas field colouring cost at most ~2 % of the real-time budget.",
        "journal 2026-10-04", FeatureSwitch::appSetting,
        { "pressureWaves", "", "" } },
    OffByDefaultFeature {
        "Trackside microphone",
        "The car heard from beside its lane as it loops past (Doppler, ground, air absorption).",
        "The 3-D view's settings: Trackside microphone, or Listen > Pass-by",
        "The default sound byte-identical with it off; real time not measured.",
        "journal 2026-11-12", FeatureSwitch::appSetting,
        { "tracksideMicrophone", "", "" } },
    OffByDefaultFeature {
        "Mechanical sound layer",
        "A mechanical noise texture mixed over the engine (the starter keeps its own level).",
        "Listen > Audio workshop: the Structure / mechanical fader",
        "Turned off by the owner's ear: the mix fell 0 to 5.7 dB (I5 -5.7, 2JZ -5.3) and darkened.",
        "journal 2026-10-12", FeatureSwitch::appSetting,
        { "mechanicalGain", "", "" } },
    OffByDefaultFeature {
        "Capture mode",
        "The voicing catalogue's listening voicing instead of the physical reference mix.",
        "Listen > Audio workshop: Capture mode",
        "Not measured: it changes the listening chain only, never the physics.",
        "not measured", FeatureSwitch::appSetting,
        { "captureVoiced", "", "" } },
};

/** "Engine file", "ECU table", "App setting". */
[[nodiscard]] constexpr std::string_view featureSwitchName(FeatureSwitch kind) noexcept {
    switch (kind) {
    case FeatureSwitch::engineFile: return "Engine file";
    case FeatureSwitch::ecuTable: return "ECU table";
    case FeatureSwitch::appSetting: return "App setting";
    }
    return {};
}

} // namespace enginelab
