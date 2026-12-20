#pragma once

/** Loop-scavenging quality for a crankcase-scavenged two-stroke.
 *
 * The simulator gives a two-stroke one well-mixed cylinder cell with the
 * transfer and exhaust ports as orifices onto it. That geometry *is* perfect
 * mixing: whatever leaves the exhaust port carries the cylinder's mean
 * composition, so trapping becomes a function of delivery ratio with no engine
 * speed in it anywhere. Measured on the catalogue RD350 (journal 2026-10-21),
 * trapping ran 0.448 at 2,000 rpm to 0.807 at 9,000 purely along that
 * relation, and the torque curve climbed to the rev limiter instead of falling
 * away after its peak.
 *
 * A real loop-scavenged cylinder is not mixed. The transfer ports aim the
 * incoming charge up the wall away from the exhaust port; it loops over the
 * head and comes down, pushing burned gas out ahead of it. Until that front
 * reaches the exhaust port, what leaves is burned gas and the engine is
 * *displacing*. After it arrives, fresh charge starts escaping and the engine
 * is *mixing*. Those two are the classical bounds on scavenging efficiency,
 *
 *     perfect displacement: SE = min(DR, 1)
 *     perfect mixing:       SE = 1 - exp(-DR)
 *
 * and every real engine sits between them (Benson-Brandham's two-phase model
 * is exactly this: displacement, then mixing). The simulator was pinned to the
 * lower bound.
 *
 * What puts an engine between the bounds is how much charge it has delivered
 * when the front reaches the exhaust port. The front needs one loop length of
 * travel; travel is the time integral of the jet velocity, and the delivered
 * volume is that same integral times the transfer ports' Cd*A. So the front
 * arrives at a fixed delivered volume, Cd*A*loop length, whatever the engine
 * speed: the model makes scavenging efficiency a function of the scavenge
 * ratio and the porting, as single-cycle rigs measure it (Sher, Prog. Energy
 * Combust. Sci. 16, 1990; Sweeney et al., SAE 850178: a cylinder's ranking
 * and its SE spread hold at every speed). A real two-stroke scavenges better
 * near its tuned speed because the pipe delivers more there, not through a
 * race against the port window. Measured on the catalogue RD350 (journal
 * 2026-11-14): trapped-charge SE 0.79-0.83 over 3,000-9,000 rpm at delivery
 * ratios 0.73-0.96, flat in speed.
 *
 * The front's progress is *integrated*, not predicted from one sample. An
 * earlier version took the jet velocity once, at the instant the transfers
 * opened, and divided the loop length by it to get a transit time. That put
 * the whole model on the single jitteriest quantity available: in the
 * 5,000-6,000 rpm band the exhaust pipe's returning wave sits near the port
 * opening, so the cylinder pressure at that instant swings cycle to cycle, and
 * the loop closed -- strong jet, more trapped, more exhaust energy, stronger
 * wave, different pressure at the next opening. The RD350's brake torque then
 * failed to hold at all there: 13.3 to 37.6 N.m around a 25.6 N.m mean at
 * 5,999 rpm, against 6 % spread with the model switched off (journal
 * 2026-10-21). A front does not travel at the orifice velocity of one instant
 * anyway, so integrating is both the cheaper and the truer answer.
 *
 * The progress is a state, never a derivative of the flow the bias modulates:
 * the velocity comes from the *transfer* port's pressure difference, while the
 * bias acts on the *exhaust* port's outflow composition. A bias derived from
 * its own flow over-determines the orifice and its gain grows as the time step
 * shrinks (`CLAUDE.md`: "a flow bias must be a state, never a derivative of
 * the flow it drives").
 */

#include <algorithm>
#include <cmath>

namespace enginelab {

/** Per-cylinder scavenging state, reset when the transfer ports open.
 *
 * `frontProgress` counts loop lengths the fresh front has travelled this
 * window: 1.0 is the exhaust port. It is integrated sub-step by sub-step from
 * the transfer jet's velocity, so a window that shuts early leaves it short
 * and a window with no pressure behind the jet does not advance it at all.
 */
struct TwoStrokeScavengeState final {
    /** Loop lengths travelled since the transfer ports opened. */
    double frontProgress { 0.0 };
    /** This cylinder's loop length, held for the window. Zero disables the
     *  model and restores the perfectly mixed cylinder exactly. */
    double loopLengthM { 0.0 };
    /** False until the window has been opened at least once. */
    bool open { false };
};

/** Smooth 0->1 ramp. A hard switch between the displacement and mixing phases
 * would step the exhaust boundary's composition inside one sub-step, and a step
 * at a solver boundary rings; the classical two-phase model's corner is not
 * physical anyway, since the front arrives over a finite spread.
 *
 * The ramp's WIDTH is one further loop length of travel, not the rest of the
 * window. Once the front reaches the exhaust port the loop has broken down, and
 * a turbulent jet mixes over roughly the same timescale it needed to arrive.
 * Spreading the breakdown over the whole remaining window instead gave a lugged
 * engine a gentle ramp across 90 % of a 10.7 ms window, where a through-flowing
 * cylinder is fully mixed (or worse) for almost all of it: trapping at 2,000
 * rpm came out 0.73 against a measured 0.45, and torque 48.8 N.m against about
 * 29 (journal 2026-10-21). */
[[nodiscard]] constexpr double smoothRamp(double t) noexcept {
    if (!(t > 0.0)) return 0.0;
    if (t >= 1.0) return 1.0;
    return t * t * (3.0 - 2.0 * t);
}

/** Open a scavenging window. `loopLengthM` is the distance the front covers to
 *  reach the exhaust port: up the far wall, over the head and back down. */
inline void openScavengeWindow(
    TwoStrokeScavengeState& state, double loopLengthM) noexcept {
    state.frontProgress = 0.0;
    state.loopLengthM = std::max(0.0, loopLengthM);
    state.open = true;
}

/** Advance the front by one sub-step at the transfer jet's current velocity.
 *
 * `jetVelocityMps` is taken from the crankcase-to-cylinder pressure difference
 * -- not from the port mass flow, which this bias goes on to shape. A
 * non-positive velocity leaves the front where it is: there is nothing pushing
 * it. */
inline void advanceScavengeWindow(TwoStrokeScavengeState& state,
    double jetVelocityMps, double dtSeconds) noexcept {
    if (!state.open || !(state.loopLengthM > 0.0)) return;
    if (!(jetVelocityMps > 0.0) || !(dtSeconds > 0.0)) return;
    state.frontProgress += jetVelocityMps * dtSeconds / state.loopLengthM;
}

inline void closeScavengeWindow(TwoStrokeScavengeState& state) noexcept {
    state.open = false;
    state.frontProgress = 0.0;
}

/** How much of the exhaust outflow is drawn from the fully mixed cylinder
 * rather than from its burned gas, in [0, 1].
 *
 * 0 is perfect displacement: the port is passing burned gas only, and every
 * molecule of fresh charge admitted so far is kept. 1 is perfect mixing, the
 * behaviour the simulator had unconditionally. The window runs from 0 towards 1
 * as the front arrives and the loop breaks down.
 *
 * Returns 1 for a closed window or an unknown geometry, so an engine without a
 * loop length behaves exactly as it did before this existed.
 */
[[nodiscard]] inline double scavengeMixedFraction(
    const TwoStrokeScavengeState& state) noexcept {
    if (!state.open || !(state.loopLengthM > 0.0)) return 1.0;
    return smoothRamp(state.frontProgress - 1.0);
}

/** Scavenging efficiency of the two classical bounds, for tests and for
 * reporting. `deliveryRatio` is delivered charge over cylinder trapped volume
 * at port closure, both as mass. */
[[nodiscard]] inline double perfectDisplacementEfficiency(
    double deliveryRatio) noexcept {
    return std::clamp(deliveryRatio, 0.0, 1.0);
}

[[nodiscard]] inline double perfectMixingEfficiency(
    double deliveryRatio) noexcept {
    if (!(deliveryRatio > 0.0)) return 0.0;
    return 1.0 - std::exp(-deliveryRatio);
}

/** Four species in one consistent unit: mass fractions at the exhaust port. */
struct ScavengeOutflowDensities final {
    double oxygen { 0.0 };
    double inert { 0.0 };
    double fuel { 0.0 };
    double burned { 0.0 };
};

/** The gas the cylinder held when its transfer ports opened, tracked as its
 * own inventory through the window (Benson-Brandham's "original contents").
 *
 * Displacement is a claim about WHICH gas leaves: the cylinder's previous
 * contents before the delivered charge. A single well-mixed cell cannot say
 * which molecules those are -- nitrogen in particular belongs to fresh air and
 * to residual alike -- so the zone is carried explicitly: its species masses
 * are set from the cylinder when the window opens, drawn down by whatever
 * leaves through either port, and topped up by exhaust gas the pipe pushes
 * back in. Its composition is therefore the residual's own, measured, with no
 * stoichiometric ratio assumed: a lean residual keeps its oxygen, a rich one
 * its fuel.
 *
 * The delivered charge is everything else in the cylinder. Backflow from the
 * crankcase is part of the delivery stream even if it carries burned gas
 * pushed into the transfers earlier, which is how the two-zone models count
 * it (Blair 1996, ch. 3; Benson & Brandham 1969).
 */
struct ScavengeResidualZone final {
    double oxygenKg { 0.0 };
    double inertKg { 0.0 };
    double fuelKg { 0.0 };
    double burnedKg { 0.0 };

    [[nodiscard]] constexpr double massKg() const noexcept {
        return oxygenKg + inertKg + fuelKg + burnedKg;
    }
};

/** Scale the zone by `keep` in [0, 1]: a draw at its own composition. */
inline void scaleResidualZone(ScavengeResidualZone& zone, double keep) noexcept {
    const auto k = std::clamp(keep, 0.0, 1.0);
    zone.oxygenKg *= k;
    zone.inertKg *= k;
    zone.fuelKg *= k;
    zone.burnedKg *= k;
}

/** Hold the zone within `held`, the cylinder's own species masses, by scaling
 * it whole.
 *
 * The zone's accounting is approximate over a coupling interval (its share is
 * time-averaged while the port's flux varies), so a species of the zone can
 * drift a little past the cylinder's holding. Clipping each species alone
 * would change the zone's composition and break its element balance -- the
 * nitrogen that came with its oxygen and products -- and that error then
 * leaves through the port into the charge that stays. A uniform scale keeps
 * the composition, so the balance the zone started with is kept. */
inline void holdResidualZoneWithin(ScavengeResidualZone& zone,
    const ScavengeResidualZone& held) noexcept {
    auto keep = 1.0;
    const auto limit = [&keep](double zoneKg, double heldKg) {
        if (zoneKg > heldKg && zoneKg > 0.0)
            keep = std::min(keep, std::max(0.0, heldKg) / zoneKg);
    };
    limit(zone.oxygenKg, held.oxygenKg);
    limit(zone.inertKg, held.inertKg);
    limit(zone.fuelKg, held.fuelKg);
    limit(zone.burnedKg, held.burnedKg);
    if (keep < 1.0) scaleResidualZone(zone, keep);
}

/** Share of the exhaust outflow drawn from the residual zone rather than from
 * the mixed cylinder, in [0, 1].
 *
 * `1 - mixedFraction` is the model's claim; the second factor only keeps the
 * claim within what the zone can supply over one coupling interval. If
 * `maximumOutflowKg` bounds the mass the port can pass in that interval, then
 * a share w with
 *
 *     w <= (M_res / dm_max) (1 - dm_max / M)
 *
 * can never draw any species below zero, whatever the two compositions: the
 * zone gives at most w dm <= M_res of its own gas and the mixed part at most
 * the fraction dm/M of each species. Above that bound the share falls
 * linearly to zero as the zone empties, which is the end of displacement:
 * nothing of the original contents is left to push out.
 */
[[nodiscard]] inline double residualOutflowShare(double mixedFraction,
    double residualMassKg, double cylinderMassKg,
    double maximumOutflowKg) noexcept {
    const auto claim = 1.0 - std::clamp(mixedFraction, 0.0, 1.0);
    if (!(claim > 0.0) || !(residualMassKg > 0.0) || !(cylinderMassKg > 0.0))
        return 0.0;
    if (!(maximumOutflowKg > 0.0)) return claim;
    const auto capacity = residualMassKg / maximumOutflowKg
        * std::max(0.0, 1.0 - maximumOutflowKg / cylinderMassKg);
    return claim * std::clamp(capacity, 0.0, 1.0);
}

/** Mass fractions of the gas leaving through the exhaust port: the share
 * `residualShare` at the zone's composition, the rest at the cylinder's mean.
 * Returns the cylinder's own fractions when the share is zero. */
[[nodiscard]] inline ScavengeOutflowDensities scavengedOutflowFractions(
    const ScavengeOutflowDensities& cylinderFractions,
    const ScavengeResidualZone& zone, double residualShare) noexcept {
    const auto w = std::clamp(residualShare, 0.0, 1.0);
    const auto zoneMass = zone.massKg();
    if (!(w > 0.0) || !(zoneMass > 0.0)) return cylinderFractions;
    const auto inverse = 1.0 / zoneMass;
    // A zone drawn down to a subnormal mass overflows its inverse, and a
    // species it no longer holds then reads 0 x inf = NaN (a constant-volume
    // cylinder at DR 1.5, a quarter mixed, journal 2026-11-26). Nothing is
    // left to displace: the port passes the cylinder's mean.
    if (!std::isfinite(inverse)) return cylinderFractions;
    return {
        (1.0 - w) * cylinderFractions.oxygen + w * zone.oxygenKg * inverse,
        (1.0 - w) * cylinderFractions.inert + w * zone.inertKg * inverse,
        (1.0 - w) * cylinderFractions.fuel + w * zone.fuelKg * inverse,
        (1.0 - w) * cylinderFractions.burned + w * zone.burnedKg * inverse,
    };
}

/** Account for `outflowKg` (> 0) that left through the exhaust port with the
 * time-averaged residual share `residualShare`, from a cylinder of mass
 * `cylinderMassKg` before the draw: the zone gives w dm of its own gas and its
 * proportion M_res/M of the mixed rest. */
inline void drawResidualZoneThroughExhaust(ScavengeResidualZone& zone,
    double outflowKg, double residualShare, double cylinderMassKg) noexcept {
    const auto zoneMass = zone.massKg();
    if (!(outflowKg > 0.0) || !(zoneMass > 0.0) || !(cylinderMassKg > 0.0)) return;
    const auto w = std::clamp(residualShare, 0.0, 1.0);
    const auto drawn = w * outflowKg
        + (1.0 - w) * outflowKg * zoneMass / cylinderMassKg;
    scaleResidualZone(zone, 1.0 - drawn / zoneMass);
}

/** A cylinder's measured scavenging curve (Blair, Design and Simulation of
 * Two-Stroke Engines, SAE 1996, Sec. 3.3.1-3.3.2): on the single-cycle gas
 * rig (constant volume, isothermal, isobaric) the scavenging efficiency by
 * volume follows
 *
 *     ln(1 - SE_v) = K0 + K1 SR_v + K2 SR_v^2              (Eq. 3.3.3)
 *
 * with K0, K1 and K2 fitted per cylinder (his Fig. 3.16: YAM14, a good 5-port
 * loop cylinder, 0.029204, -1.0508, -0.34226). No two-phase model
 * (displacement then mixing, Benson-Brandham) fits any cylinder QUB tested:
 * their log slopes lie between -1 and -2. The gas leaving through the exhaust
 * port then has the volumetric purity (Eq. 3.3.12)
 *
 *     Pi_e = 1 + (K1 + 2 K2 SR_v) exp(K0 + K1 SR_v + K2 SR_v^2)
 *
 * and a simulation finds SR_v from the cylinder's present SE_v by inverting
 * Eq. 3.3.3 (his Sec. 3.3.4). `enabled` false: the front race above. */
struct ScavengeCurve final {
    bool enabled { false };
    double k0 { 0.0 };
    double k1 { 0.0 };
    double k2 { 0.0 };
};

/** SR_v on the curve where the cylinder's scavenging efficiency by volume is
 * `scavengingEfficiencyV`: the root of K2 x^2 + K1 x + (K0 - ln(1 - SE_v)) = 0
 * on the curve's rising branch, in the conjugate form 2c / (-K1 + sqrt(D)),
 * which holds for K2 of either sign and for K2 = 0. Zero below the curve's
 * own SE at SR = 0 (K0 < 0); the turning point SR* = -K1 / 2K2 past the
 * curve's top (K2 > 0). */
[[nodiscard]] inline double scavengeRatioOnCurve(const ScavengeCurve& curve,
    double scavengingEfficiencyV) noexcept {
    const auto se = std::clamp(scavengingEfficiencyV, 0.0, 1.0 - 1.0e-12);
    const auto c = curve.k0 - std::log(1.0 - se);
    const auto discriminant = std::max(0.0, curve.k1 * curve.k1 - 4.0 * curve.k2 * c);
    const auto denominator = -curve.k1 + std::sqrt(discriminant);
    if (!(denominator > 0.0)) return 0.0;
    return std::max(0.0, 2.0 * c / denominator);
}

/** Blair's Eq. 3.3.12: the volumetric purity of the gas entering the exhaust
 * port at scavenge ratio `scavengeRatioV`, held in [0, 1]. */
[[nodiscard]] inline double exhaustPortPurityOnCurve(const ScavengeCurve& curve,
    double scavengeRatioV) noexcept {
    const auto x = std::max(0.0, scavengeRatioV);
    const auto purity = 1.0 + (curve.k1 + 2.0 * curve.k2 * x)
        * std::exp(curve.k0 + curve.k1 * x + curve.k2 * x * x);
    return std::clamp(purity, 0.0, 1.0);
}

/** The mixed fraction (as `scavengeMixedFraction` returns it) that makes the
 * exhaust outflow carry Blair's purity.
 *
 * The port is offered a mass share w of the residual zone's gas and 1 - w of
 * the cylinder's mean; with one temperature and one pressure, volume is
 * moles, so the delivered charge's volume fraction in the mean is SE_v and in
 * the outflow
 *
 *     Pi_e = (1 - w) SE_v / M_mean / (w / M_zone + (1 - w) / M_mean)
 *
 * (M: molar masses), solved for w. A purity at or above the cylinder's own
 * (a curve steeper than mixing never gives one, a short-circuiting cylinder
 * such as YAM12 does at low SR_v) is held at mixing: the zone can hold fresh
 * charge back, it cannot send it out first. */
[[nodiscard]] inline double mixedFractionOnCurve(const ScavengeCurve& curve,
    double scavengingEfficiencyV, double zoneMolarMassKg,
    double meanMolarMassKg) noexcept {
    if (!(zoneMolarMassKg > 0.0) || !(meanMolarMassKg > 0.0)) return 1.0;
    const auto se = std::clamp(scavengingEfficiencyV, 0.0, 1.0);
    const auto purity = exhaustPortPurityOnCurve(curve, scavengeRatioOnCurve(curve, se));
    if (!(purity < se)) return 1.0;
    const auto residual = (se - purity) / meanMolarMassKg;
    const auto share = residual / (purity / zoneMolarMassKg + residual);
    return 1.0 - std::clamp(share, 0.0, 1.0);
}

} // namespace enginelab
