#pragma once

// MasConverter — "generate a CIAS element (leaf) from a MAS magnetic part".
//
// MAS is the only family with THREE origins:
//   REQUIREMENTS (ideal): the coupled-inductor model from inputs.designRequirements
//       (magnetizingInductance + turnsRatios + leakageInductance).
//   DATASHEET           : the coupled-inductor model from the bound catalog part's
//       manufacturerInfo.datasheetInfo.electrical configuration entry (per-winding/magnetizing
//       inductance, stated turnsRatios, leakage or coupling coefficient).
//   MKF_MODEL           : full physical model via MKF export_magnetic_as_subcircuit, carried in
//       the component's outputs.spiceSubcircuit by the bind step (CIAS ABT #947).
//
// Per the CIAS rule, a transformer is ONE multi-winding component (coupling lives INSIDE its MAS
// model, never as a CIAS edge). So the leaf has a single magnetic component "T" whose winding
// terminals are the pins primary_start/primary_end/secondary{i}_start/secondary{i}_end. The CIAS
// emitter (P2) expands that one component into L (per winding) + K when emitting SPICE, deriving
// each winding's K from the atom's leakageInductance (k_i = sqrt(1 - Llk_i/Lp), capped just below
// unity for matrix conditioning).

#include <nlohmann/json.hpp>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>
#include "Fidelity.hpp"

namespace MAS {

// Why a MAS lowering refused a part. Callers decide on this enum, never on the message text.
enum class MasErrorReason {
    MissingField,              // a value the model needs is not stated; fields() names it
    WindingMismatch,           // the part's windings do not realise the circuit's wiring
    AmbiguousConfiguration,    // several datasheet wiring configurations qualify
    LeakageUnavailable,        // a common-mode choke states no leakage, and no leakage provider was given
    LeakageInvalid,            // a stated or provided leakage cannot be realised (count, sign, >= the limit)
    MultiLineLeakageUnmapped,  // a stated CMC leakage on a choke with more than two lines (no pairwise mapping)
    DcResistanceCountMismatch, // dcResistances does not have one entry per winding
    DcResistanceMissing,       // DATASHEET: the configuration entry states no winding resistance: no dcResistance
                               // (inductor, chipBead) / dcResistances (multi-winding subtypes); unstated is not zero
    LeakageMissing,            // DATASHEET: a multi-winding (transformer / coupledInductor) entry states neither
                               // leakageInductance nor couplingCoefficient (unstated is not k = 1)
    DmImpedanceCurveInvalid,   // differentialModeImpedancePoints cannot be read: frequencies not strictly ascending
                               // or <= 0, a magnitude missing or <= 0, or points parameterised by current / winding
    DmImpedanceNotInductive,   // differentialModeImpedancePoints has no inductive region (|Z| rising at about
                               // 20 dB/decade over at least DM_INDUCTIVE_REGION_MIN_DECADES)
    BeadSingleImpedancePoint,  // a chip bead states one |Z| figure (the usual 100 MHz one) and no R / X curve
    BeadImpedanceMagnitudeOnly, // a chip bead states |Z| at several frequencies but not its R and X: the split between
                               // inductance and loss, which the bead model is made of, is not stated
    BeadImpedanceCurveInvalid  // resistancePoints / reactancePoints cannot be fitted: frequencies not strictly ascending
                               // or <= 0, a negative resistance, points parameterised by current / winding, fewer than
                               // BEAD_FIT_MIN_POINTS points up to the |Z| peak, or a curve no L parallel R can follow
};

// Where a DATASHEET lowering took a multi-winding part's leakage from (decision of 2026-12-08). Callers read this,
// never a message.
enum class LeakageSource {
    STATED_LEAKAGE_INDUCTANCE,   // the entry's leakageInductance
    COUPLING_COEFFICIENT,        // the entry's couplingCoefficient, Llk = Lp*(1 - k^2)
    LEAKAGE_FROM_DM_IMPEDANCE,   // a common-mode choke's differentialModeImpedancePoints, inductive region
    LEAKAGE_PROVIDER             // the caller's leakageOf (MKF)
};

// The inductive region of a common-mode choke's differential-mode impedance curve (Alf, 2026-12-08): consecutive
// points whose segment slope d log|Z| / d log f lies in [DM_INDUCTIVE_SLOPE_MIN, DM_INDUCTIVE_SLOPE_MAX] (an inductor
// rises at 20 dB/decade, slope 1; the band is 16..24 dB/decade). The longest such run in decades is the region (on a
// tie, the lower-frequency run); shorter than DM_INDUCTIVE_REGION_MIN_DECADES -> DmImpedanceNotInductive. The
// differential-mode inductance is the mean of |Z|/(2 pi f) over the region's points; it is the TOTAL differential-mode
// inductance (both lines in series, opposed), the same quantity as a stated CMC leakageInductance, and is carried
// the same way.
constexpr double DM_INDUCTIVE_SLOPE_MIN = 0.8;
constexpr double DM_INDUCTIVE_SLOPE_MAX = 1.2;
constexpr double DM_INDUCTIVE_REGION_MIN_DECADES = 0.5;

struct DmInductiveRegion {
    double frequencyMin;      // [Hz] first point of the region
    double frequencyMax;      // [Hz] last point of the region
    size_t points;            // points in the region
    double inductance;        // [H] mean |Z|/(2 pi f) over the region: the total differential-mode inductance
};

// The DATASHEET model of a chip bead (subtype chipBead; Alf, 2026-12-12): the DC resistance in series with at most two
// sections of (inductance parallel resistance), no capacitor, fitted to the maker's R(f) and X(f) curves.
//
// Fit: least squares on the complex impedance, each point weighted by 1/|Z|^2 (a relative error), elements >= 0, the DC
// resistance fixed at the record's value. Deterministic: the two corner frequencies R/(2 pi L) are searched on a grid and
// refined, and for a given pair the two resistances are the exact non-negative linear least-squares solution.
//   * Points: the frequencies at which both curves have a point, from the first up to the peak of |Z|. The model has no
//     capacitor, so its |Z| never falls; past the peak (the bead's self-resonance) the part is capacitive and the
//     model cannot follow. frequencyMax < curveFrequencyMax says that the curve went further: above frequencyMax the
//     model keeps its high-frequency resistance while the part's impedance falls.
//   * Corner frequencies stay inside [frequencyMin, frequencyMax]: the curve states nothing about a section whose
//     corner lies outside it. A best fit that wants one outside ends ON the edge, and cornersInsideCurve is false.
//   * A section whose best resistance is zero is a short and is left out: sections then has one entry.
// No acceptance limit is applied: rmsImpedanceError / maxImpedanceError state how good the fit is.
constexpr size_t BEAD_FIT_MIN_POINTS = 3;   // two equations (R, X) per point; the four unknowns need an overdetermined set

struct ChipBeadSection {
    double inductance;        // [H]
    double resistance;        // [ohm], in parallel with the inductance
};

// How the model treats the DC current through the bead. Callers read this, never a message.
enum class BeadDcCurrentEffect {
    NO_DC_CURRENT_EFFECT      // the makers' curves are measured without DC current: the model has the zero-current
                              // impedance at every current, while a real bead loses inductance as the current grows
};

struct ChipBeadModel {
    double dcResistance;                     // [ohm]
    std::vector<ChipBeadSection> sections;   // one or two, the lower corner frequency first
    size_t points;                           // points fitted
    double frequencyMin;                     // [Hz] first point fitted
    double frequencyMax;                     // [Hz] last point fitted (the peak of |Z|)
    double curveFrequencyMax;                // [Hz] last point of the curve
    bool cornersInsideCurve;                 // false: a section's corner frequency sits on the edge of the fitted band
    double rmsImpedanceError;                // relative error of |Z|, root mean square over the fitted points
    double maxImpedanceError;                // relative error of |Z|, largest over the fitted points
    BeadDcCurrentEffect dcCurrentEffect;
};

// What a lowering decided, as data. mas_to_cias(...) == mas_lower(...).leaf.
struct MasLowering {
    nlohmann::json leaf;
    std::optional<LeakageSource> leakageSource;   // DATASHEET multi-winding entries only
    std::optional<DmInductiveRegion> dmRegion;    // LEAKAGE_FROM_DM_IMPEDANCE only
    std::optional<ChipBeadModel> chipBead;        // DATASHEET chipBead entries only
};

class MasConversionError : public std::runtime_error {
public:
    MasConversionError(MasErrorReason reason, std::vector<std::string> fields, const std::string& message)
        : std::runtime_error(message), reason_(reason), fields_(std::move(fields)) {}
    MasErrorReason reason() const { return reason_; }
    const std::vector<std::string>& fields() const { return fields_; }
private:
    MasErrorReason reason_;
    std::vector<std::string> fields_;
};

// wiredSecondaries: the number of secondary windings the circuit wires on this component (secondary{i} pins,
// i = 1..n). Used ONLY for a bound catalogue record, which carries no inputs.designRequirements to state its
// winding shape; a document with designRequirements takes the shape from its turnsRatios, as before.
//
// DATASHEET winding resistance: an inductor or chipBead entry's dcResistance, or every stated dcResistances entry of a
// multi-winding entry, is rendered as a series R in its winding (primary first, then secondary 1..n), so the
// leaf is then T + one R per winding (MAS schemas/magnetic.json states the field per subtype).
// A DATASHEET entry without its winding resistance is refused (DcResistanceMissing); a transformer / coupledInductor entry
// with neither leakageInductance nor couplingCoefficient is refused (LeakageMissing). ABT #3021.
//
// DATASHEET chip bead: realises a single-winding slot (primary_start / primary_end), like an inductor. Leaf:
// primary_start - Rpri - (T parallel Rbead1) - (T2 parallel Rbead2) - primary_end (see ChipBeadModel).
//
// leakageOf (ABT #2705, Alf 2026-12-01 round 3): the caller-injected leakage source for a common-mode choke that
// states no leakageInductance. It takes the whole PEAS magnetic record and returns one leakage inductance per
// secondary (secondary 1..n, henries), each referred to the primary as the short-circuit inductance
// Lp*(1 - k^2) (the quantity MKF's calculate_leakage_inductance returns, and the one the CIAS emitter turns into
// K). It throws when it cannot compute it. MAS never computes leakage itself; an empty leakageOf and no stated
// leakage throws MasConversionError(LeakageUnavailable).
//
// Common-mode choke leakage, in order: a stated leakageInductance; else differentialModeImpedancePoints (the
// inductive region above; a curve without one is refused, DmImpedanceNotInductive, never passed on); else leakageOf;
// else LeakageUnavailable.
using LeakageOf = std::function<std::vector<double>(const nlohmann::json& magneticRecord)>;

nlohmann::json mas_to_cias(const nlohmann::json& peas,
                           const PEAS::Fidelity& fidelity,
                           const std::string& name = "transformer",
                           std::optional<size_t> wiredSecondaries = std::nullopt,
                           const LeakageOf& leakageOf = {});

MasLowering mas_lower(const nlohmann::json& peas,
                      const PEAS::Fidelity& fidelity,
                      const std::string& name = "transformer",
                      std::optional<size_t> wiredSecondaries = std::nullopt,
                      const LeakageOf& leakageOf = {});

} // namespace MAS
