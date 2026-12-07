#include "MasConverter.hpp"
#include "MAS.hpp"           // quicktype-generated typed structs (build/MAS.hpp)
#include "Dimension.hpp"     // PEAS::resolve_dimensional_values (typed + scalar)
#include "DimensionJson.hpp" // PEAS::resolve_dimensional_values (nlohmann::json overload)

#include <stdexcept>
#include <vector>
#include <string>
#include <algorithm>
#include <cmath>

namespace MAS {

using nlohmann::json;

namespace {

// One magnetic component carrying the coupled-inductor model (magnetizingInductance + turnsRatios +
// per-secondary leakageInductance). The CIAS emitter expands it into L (per winding) + K, deriving
// each k_i = sqrt(1 - Llk_i/Lp) from the leakage array — leakage is the CARRIED quantity, K the
// emitter's derivation (it also validates Llk < Lp and caps the emitted K just below unity so the
// coupled-L matrix never goes singular in ngspice). An absent/empty leakage array means near-ideal
// coupling (the emitter's capped k=1). `leakage` is a json array of dimensionWithTolerance entries,
// or null to omit the field.
json make_magnetic_atom(double lp, const std::vector<double>& turnsRatios, const json& leakage) {
    json ratios = json::array();
    for (double n : turnsRatios) ratios.push_back(json{{"nominal", n}});

    json atom;
    atom["magnetic"] = json::object();
    atom["inputs"]["designRequirements"]["magnetizingInductance"]["nominal"] = lp;
    atom["inputs"]["designRequirements"]["turnsRatios"] = ratios;
    if (leakage.is_array() && !leakage.empty())
        atom["inputs"]["designRequirements"]["leakageInductance"] = leakage;
    return atom;
}

// The datasheetInfo.electrical configuration entry that realizes this leaf's winding shape.
// `electrical` has one entry per connection configuration (subtype-discriminated oneOf); a converter
// transformer/coupled-inductor slot (nsec > 0 secondaries) is realized by a `transformer` or
// `coupledInductor` (or `commonModeChoke`, ABT #2705) entry, a single-winding slot by an `inductor` entry.
// chipBead wirings are a different circuit role and never candidates here. When several entries qualify,
// narrow by a matching stated turnsRatios count; still-ambiguous data throws (the bind step must
// record which configuration was selected — no silent pick).
const json& select_datasheet_electrical(const json& electrical, size_t nsec,
                                        const std::string& name) {
    std::vector<const json*> hits;
    for (const auto& e : electrical) {
        if (!e.is_object() || !e.contains("subtype") || !e.at("subtype").is_string())
            throw MasConversionError(MasErrorReason::MissingField, {"manufacturerInfo.datasheetInfo.electrical.subtype"},
                                     "MAS DATASHEET: malformed datasheetInfo.electrical entry of '" +
                                     name + "' (missing subtype discriminator)");
        const std::string st = e.at("subtype").get<std::string>();
        // A common-mode choke is a coupled multi-winding part too (one winding per line, ABT #2705): it realises a
        // slot wired with secondaries. Its circuit role (line filter) is the circuit's business, not this choice.
        const bool multi = (st == "transformer" || st == "coupledInductor" || st == "commonModeChoke");
        if (nsec > 0 ? multi : st == "inductor") hits.push_back(&e);
    }
    if (hits.empty())
        throw MasConversionError(MasErrorReason::WindingMismatch, {},
            "MAS DATASHEET: no " +
            std::string(nsec > 0 ? "transformer, coupledInductor or commonModeChoke" : "inductor") +
            " entry in datasheetInfo.electrical of '" + name + "' (" +
            std::to_string(electrical.size()) + " configuration(s) present)");
    if (hits.size() > 1) {
        // Several qualifying wirings: keep only those whose stated turnsRatios count matches the
        // circuit's winding count (selection on data, not a default).
        std::vector<const json*> narrowed;
        for (const json* e : hits)
            if (e->contains("turnsRatios") && e->at("turnsRatios").is_array()
                && e->at("turnsRatios").size() == nsec)
                narrowed.push_back(e);
        if (narrowed.size() == 1) return *narrowed[0];
        auto label = [](const json* e) {
            return e->contains("name") && e->at("name").is_string() ? e->at("name").get<std::string>()
                                                                   : std::string("<unnamed>");
        };
        if (narrowed.empty()) {
            // Several wirings, none with this many secondaries (e.g. a flyback transformer filed as
            // "all windings" + "auxiliary windings open", bound into a circuit wanting neither count).
            std::string configs;
            for (const json* e : hits) {
                if (!configs.empty()) configs += ", ";
                configs += label(e) + " (" +
                           (e->contains("turnsRatios") && e->at("turnsRatios").is_array()
                                ? std::to_string(e->at("turnsRatios").size())
                                : std::string("no turnsRatios")) + ")";
            }
            throw MasConversionError(MasErrorReason::WindingMismatch, {},
                                     "MAS DATASHEET: no wiring configuration of '" + name + "' has " +
                                     std::to_string(nsec) + " secondary winding(s) — configurations: " +
                                     configs);
        }
        std::string names;
        for (const json* e : narrowed) {
            if (!names.empty()) names += ", ";
            names += label(e);
        }
        throw MasConversionError(MasErrorReason::AmbiguousConfiguration, {},
                                 "MAS DATASHEET: ambiguous datasheetInfo.electrical of '" + name +
                                 "' — " + std::to_string(narrowed.size()) +
                                 " qualifying configurations (" + names +
                                 "); the part data must disambiguate the wiring");
    }
    return *hits[0];
}

// DATASHEET origin: the coupled-inductor atom built from the bound part's
// magnetic.manufacturerInfo.datasheetInfo.electrical entry — per-winding/magnetizing inductance,
// stated turns ratios, and the leakage (or coupling coefficient, converted via Llk = Lp*(1-k^2))
// the CIAS emitter derives K from. `nsec` (the circuit's winding count, from the seed's
// designRequirements.turnsRatios) is the wiring truth the datasheet entry must realize.
// The coil's functional description: the windings of a bound catalogue part, in order (primary first).
const json& coil_windings(const json& mag, const std::string& name) {
    if (!mag.contains("coil") || !mag.at("coil").is_object() || !mag.at("coil").contains("functionalDescription")
        || !mag.at("coil").at("functionalDescription").is_array())
        throw MasConversionError(MasErrorReason::MissingField, {"coil.functionalDescription"},
                                 "MAS DATASHEET: '" + name + "' states no coil.functionalDescription (its windings)");
    return mag.at("coil").at("functionalDescription");
}

// Winding resistance, one value per winding (primary, then secondary 1..nsec), from the entry's stated
// dcResistance (inductor) or dcResistances (multi-winding subtypes), each resolved with the PEAS resolver. Absent -> refused, DcResistanceMissing (ABT #3021: an unstated
// winding resistance is not zero; proposal §12.2 "DCR (missing -> refused, WP0)"). A
// common-mode choke entry stating ONE value carries it for every line: the catalogue states CMC resistance per
// line, and every CMC entry stating dcResistances (197 with a described coil, 2026-12-01) states exactly one.
// Any other count throws.
std::vector<double> winding_resistances(const json& e, size_t nsec, const std::string& subtype,
                                        const std::string& name) {
    std::vector<double> r;
    // MAS schemas/magnetic.json: the one-winding `inductor` entry states its winding resistance as the single
    // dimensionWithTolerance `dcResistance` (it has no `dcResistances`); transformer, coupledInductor and
    // commonModeChoke entries state the per-winding array `dcResistances`. (chipBead / cableCore also state
    // `dcResistance`, but select_datasheet_electrical never realises a converter slot with them.)
    if (subtype == "inductor") {
        if (!e.contains("dcResistance") || e.at("dcResistance").is_null())
            throw MasConversionError(MasErrorReason::DcResistanceMissing, {"dcResistance"},
                                     "MAS DATASHEET: inductor '" + name + "' states no dcResistance; an unstated "
                                     "winding resistance is not zero, so the part cannot be lowered at DATASHEET "
                                     "fidelity");
        r.push_back(PEAS::resolve_dimensional_values(e.at("dcResistance")));
        if (!(r[0] > 0.0))
            throw MasConversionError(MasErrorReason::DcResistanceCountMismatch, {"dcResistance"},
                                     "MAS DATASHEET: '" + name + "' states a non-positive winding resistance");
        return r;
    }
    if (!e.contains("dcResistances") || e.at("dcResistances").is_null())
        throw MasConversionError(MasErrorReason::DcResistanceMissing, {"dcResistances"},
                                 "MAS DATASHEET: '" + name + "' states no dcResistances; an unstated winding "
                                 "resistance is not zero, so the part cannot be lowered at DATASHEET fidelity");
    const json& d = e.at("dcResistances");
    const size_t nw = nsec + 1;
    if (!d.is_array() || d.empty())
        throw MasConversionError(MasErrorReason::DcResistanceCountMismatch, {"dcResistances"},
                                 "MAS DATASHEET: dcResistances of '" + name + "' is not a non-empty array");
    if (d.size() == nw) {
        for (const auto& v : d) r.push_back(PEAS::resolve_dimensional_values(v));
    } else if (subtype == "commonModeChoke" && d.size() == 1) {
        r.assign(nw, PEAS::resolve_dimensional_values(d.at(0)));
    } else {
        throw MasConversionError(MasErrorReason::DcResistanceCountMismatch, {"dcResistances"},
                                 "MAS DATASHEET: '" + name + "' states " + std::to_string(d.size()) +
                                 " dcResistances for " + std::to_string(nw) + " winding(s)");
    }
    for (double v : r)
        if (!(v > 0.0))
            throw MasConversionError(MasErrorReason::DcResistanceCountMismatch, {"dcResistances"},
                                     "MAS DATASHEET: '" + name + "' states a non-positive winding resistance");
    return r;
}

// The inductive region of a CMC entry's differentialModeImpedancePoints (MasConverter.hpp, DmInductiveRegion).
DmInductiveRegion dm_inductive_region(const json& pts, const std::string& name) {
    const std::vector<std::string> field = {"differentialModeImpedancePoints"};
    if (!pts.is_array() || pts.size() < 2)
        throw MasConversionError(MasErrorReason::DmImpedanceCurveInvalid, field,
                                 "MAS DATASHEET: differentialModeImpedancePoints of '" + name + "' has fewer than two points");
    std::vector<double> f, z;
    for (const auto& p : pts) {
        if (!p.is_object() || p.contains("current") || p.contains("winding"))
            throw MasConversionError(MasErrorReason::DmImpedanceCurveInvalid, field,
                                     "MAS DATASHEET: differentialModeImpedancePoints of '" + name + "' has a point "
                                     "parameterised by current or winding; only a single curve is lowered");
        if (!p.contains("frequency") || !p.at("frequency").is_number() || !p.contains("impedance")
            || !p.at("impedance").is_object() || !p.at("impedance").contains("magnitude")
            || !p.at("impedance").at("magnitude").is_number())
            throw MasConversionError(MasErrorReason::DmImpedanceCurveInvalid, field,
                                     "MAS DATASHEET: a differentialModeImpedancePoints point of '" + name +
                                     "' states no frequency or impedance.magnitude");
        f.push_back(p.at("frequency").get<double>());
        z.push_back(p.at("impedance").at("magnitude").get<double>());
        const size_t k = f.size() - 1;
        if (!std::isfinite(f[k]) || !(f[k] > 0.0) || !std::isfinite(z[k]) || !(z[k] > 0.0)
            || (k > 0 && !(f[k] > f[k - 1])))
            throw MasConversionError(MasErrorReason::DmImpedanceCurveInvalid, field,
                                     "MAS DATASHEET: differentialModeImpedancePoints of '" + name + "' needs "
                                     "strictly ascending frequencies > 0 and magnitudes > 0 (point " +
                                     std::to_string(k) + ")");
    }
    // Runs of consecutive inductive segments; segment k joins points k and k+1.
    bool found = false;
    size_t bestFirst = 0, bestLast = 0;
    double bestDecades = 0.0;
    size_t k = 0;
    const size_t nseg = f.size() - 1;
    auto inductive = [&](size_t s) {
        const double slope = std::log10(z[s + 1] / z[s]) / std::log10(f[s + 1] / f[s]);
        return slope >= DM_INDUCTIVE_SLOPE_MIN && slope <= DM_INDUCTIVE_SLOPE_MAX;
    };
    while (k < nseg) {
        if (!inductive(k)) { ++k; continue; }
        size_t last = k;
        while (last + 1 < nseg && inductive(last + 1)) ++last;
        const double decades = std::log10(f[last + 1] / f[k]);
        if (!found || decades > bestDecades) { found = true; bestDecades = decades; bestFirst = k; bestLast = last + 1; }
        k = last + 1;
    }
    if (!found || bestDecades < DM_INDUCTIVE_REGION_MIN_DECADES)
        throw MasConversionError(MasErrorReason::DmImpedanceNotInductive, field,
                                 "MAS DATASHEET: differentialModeImpedancePoints of '" + name + "' has no region "
                                 "rising at about 20 dB/decade over at least " +
                                 std::to_string(DM_INDUCTIVE_REGION_MIN_DECADES) + " decade");
    constexpr double PI = 3.14159265358979323846;
    double sum = 0.0;
    for (size_t i = bestFirst; i <= bestLast; ++i) sum += z[i] / (2.0 * PI * f[i]);
    const size_t n = bestLast - bestFirst + 1;
    return DmInductiveRegion{f[bestFirst], f[bestLast], n, sum / static_cast<double>(n)};
}

json datasheet_atom(const json& peas, size_t nsec, const std::string& name, std::vector<double>& dcr,
                    const LeakageOf& leakageOf, MasLowering& out) {
    const json& mag = peas.at("magnetic");
    if (!mag.contains("manufacturerInfo") || !mag.at("manufacturerInfo").is_object())
        throw MasConversionError(MasErrorReason::MissingField, {"manufacturerInfo"}, "MAS DATASHEET: magnetic.manufacturerInfo missing on '" + name +
                                 "' (a DATASHEET magnetic must be a bound catalog part; a designed "
                                 "core+coil magnetic needs the MKF_MODEL subcircuit export instead)");
    const json& mi = mag.at("manufacturerInfo");
    if (!mi.contains("datasheetInfo") || !mi.at("datasheetInfo").is_object()) {
        // The classic trigger: a DESIGNED magnetic (an OpenMagnetics/MKF adviser result carrying
        // core/coil + manufacturerInfo but no catalog datasheet) bound into the slot. Its real model
        // is the MKF-exported SPICE subcircuit, not a datasheet — point the user at the two ways out.
        const bool designed = mag.contains("core") || mag.contains("coil");
        throw MasConversionError(MasErrorReason::MissingField, {"manufacturerInfo.datasheetInfo"},
            "MAS DATASHEET: manufacturerInfo.datasheetInfo missing on '" + name + "'" +
            (designed ? " — this is a designed (OpenMagnetics/MKF) magnetic, not a catalog part. "
                        "Re-export it with its SPICE subcircuit (the component's outputs."
                        "spiceSubcircuit, MKF export_magnetic_as_subcircuit) to simulate the real "
                        "model, or select the ideal model for this component."
                      : ""));
    }
    const json& di = mi.at("datasheetInfo");
    if (!di.contains("electrical") || !di.at("electrical").is_array() || di.at("electrical").empty())
        throw MasConversionError(MasErrorReason::MissingField, {"manufacturerInfo.datasheetInfo.electrical"}, "MAS DATASHEET: datasheetInfo.electrical missing/empty on '" + name + "'");

    const json& e = select_datasheet_electrical(di.at("electrical"), nsec, name);
    const std::string subtype = e.at("subtype").get<std::string>();

    // Per-winding (coupledInductor) / magnetizing (transformer) / plain (inductor) inductance —
    // the one datasheet value every variant states in `inductance`.
    if (!e.contains("inductance") || e.at("inductance").is_null())
        throw MasConversionError(MasErrorReason::MissingField, {"inductance"}, "MAS DATASHEET: " + subtype + " entry of '" + name +
                                 "' has no inductance");
    const double lp = PEAS::resolve_dimensional_values(e.at("inductance"));
    // The winding resistances are read last (after the wiring, ratios and leakage are checked), so a part refused
    // for its shape is refused for that, not for a missing DCR.

    if (subtype == "commonModeChoke") {
        // One winding per line on one core. MAS defines a CMC entry's `inductance` as THE per-line common-mode
        // inductance, so every line has the same inductance and the line-to-line ratio is 1 by that definition.
        // When the record also describes its coil, the coil is checked against it (744824310: 48/48 turns); a
        // record without a coil (e.g. PLT10HN401100P0) takes its line count from the circuit wiring.
        if (mag.contains("coil") && !mag.at("coil").is_null()) {
            const json& w = coil_windings(mag, name);
            if (w.size() != nsec + 1)
                throw MasConversionError(MasErrorReason::WindingMismatch, {"coil.functionalDescription"},
                                         "MAS DATASHEET: common-mode choke '" + name + "' has " +
                                         std::to_string(w.size()) + " winding(s); the circuit wires " +
                                         std::to_string(nsec + 1));
            for (const auto& wi : w)
                if (!wi.contains("numberTurns") || !wi.at("numberTurns").is_number()
                    || wi.at("numberTurns").get<double>() != w.at(0).at("numberTurns").get<double>())
                    throw MasConversionError(MasErrorReason::WindingMismatch,
                                             {"coil.functionalDescription.numberTurns"},
                                             "MAS DATASHEET: common-mode choke '" + name + "' windings do not all "
                                             "state the same numberTurns");
        }
        const std::vector<double> ratios(nsec, 1.0);
        json leakage = json::array();
        // A total differential-mode inductance ldm (stated, or read from the DM impedance curve) -> the carried
        // primary-referred leakage (see the stated-leakage comment below for the relation).
        auto dm_to_leakage = [&](double ldm, const std::string& field) {
            if (nsec != 1)
                throw MasConversionError(MasErrorReason::MultiLineLeakageUnmapped, {field},
                                         "MAS DATASHEET: common-mode choke '" + name + "' states a differential-"
                                         "mode inductance for " + std::to_string(nsec + 1) + " lines; the "
                                         "pairwise mapping is defined for two lines only");
            if (!(ldm > 0.0) || !(ldm < 2.0 * lp))
                throw MasConversionError(MasErrorReason::LeakageInvalid, {field},
                                         "MAS DATASHEET: common-mode choke '" + name + "' has a differential-"
                                         "mode inductance that is not in (0, 2*L_cm)");
            const double k = 1.0 - 0.5 * ldm / lp;
            return lp * (1.0 - k * k);
        };
        if (e.contains("leakageInductance") && !e.at("leakageInductance").is_null()) {
            // A stated CMC leakageInductance is the TOTAL differential-mode inductance: both lines in series,
            // windings opposed (Alf 2026-12-01, round 3). In the coupled model L1 = L2 = L, M = k*L, that series-
            // opposed inductance is 2*L*(1 - k), i.e. each line's leakage L*(1 - k) is stated/2, and
            // k = 1 - (stated/2)/L. The CIAS emitter carries leakage as the primary-referred short-circuit value
            // Llk = Lp*(1 - k^2), from which it re-derives exactly this k, so that is the value carried.
            // Defined for a two-line choke only: with more lines the emitter couples secondary pairs as
            // k_i*k_j, which cannot keep every line pair at the stated DM inductance.
            const double ldm = PEAS::resolve_dimensional_values(e.at("leakageInductance"));
            leakage.push_back(json{{"nominal", dm_to_leakage(ldm, "leakageInductance")}});
            out.leakageSource = LeakageSource::STATED_LEAKAGE_INDUCTANCE;
        } else if (e.contains("differentialModeImpedancePoints") && !e.at("differentialModeImpedancePoints").is_null()) {
            // Alf 2026-12-08: the total differential-mode inductance read from the curve's inductive region
            // (dm_inductive_region), carried exactly as a stated leakageInductance. No region -> refused.
            const DmInductiveRegion region = dm_inductive_region(e.at("differentialModeImpedancePoints"), name);
            leakage.push_back(json{{"nominal", dm_to_leakage(region.inductance, "differentialModeImpedancePoints")}});
            out.leakageSource = LeakageSource::LEAKAGE_FROM_DM_IMPEDANCE;
            out.dmRegion = region;
        } else {
            // No stated leakage: it is the caller's leakage provider's to compute (MKF / PyOpenMagnetics:
            // magnetic_autocomplete on the record's core + coil, then calculate_leakage_inductance). Kirchhoff
            // and MAS never derive it. The winding layout behind that value is MKF's assumption.
            if (!leakageOf)
                throw MasConversionError(MasErrorReason::LeakageUnavailable, {"leakageInductance"},
                                         "MAS DATASHEET: common-mode choke '" + name + "' states no leakage, and "
                                         "no leakage provider was given to compute it");
            const std::vector<double> lk = leakageOf(peas);
            if (lk.size() != nsec)
                throw MasConversionError(MasErrorReason::LeakageInvalid, {"leakageInductance"},
                                         "MAS DATASHEET: the leakage provider returned " + std::to_string(lk.size()) +
                                         " value(s) for common-mode choke '" + name + "' with " +
                                         std::to_string(nsec) + " secondary line(s)");
            for (double v : lk) {
                if (!(v > 0.0) || !(v < lp))
                    throw MasConversionError(MasErrorReason::LeakageInvalid, {"leakageInductance"},
                                             "MAS DATASHEET: the leakage provider returned a leakage outside "
                                             "(0, L_cm) for common-mode choke '" + name + "'");
                leakage.push_back(json{{"nominal", v}});
            }
            out.leakageSource = LeakageSource::LEAKAGE_PROVIDER;
        }
        dcr = winding_resistances(e, nsec, subtype, name);
        return make_magnetic_atom(lp, ratios, leakage);
    }

    // Turns ratios: the datasheet-stated values, count-checked against the circuit wiring. A
    // coupledInductor stating ONE per-winding inductance and no ratios has equal windings by
    // definition — ratio 1 per secondary is derived, not defaulted. A transformer without stated
    // ratios carries no such implication and throws.
    std::vector<double> ratios;
    if (e.contains("turnsRatios") && e.at("turnsRatios").is_array() && !e.at("turnsRatios").empty()) {
        for (const auto& tr : e.at("turnsRatios"))
            ratios.push_back(PEAS::resolve_dimensional_values(tr));
        if (ratios.size() != nsec)
            throw MasConversionError(MasErrorReason::WindingMismatch, {"turnsRatios"}, "MAS DATASHEET: '" + name + "' datasheet states " +
                                     std::to_string(ratios.size()) + " turns ratio(s) but the circuit "
                                     "is wired for " + std::to_string(nsec) + " secondary winding(s)");
    } else if (nsec == 0) {
        // single-winding inductor: no ratios to state
    } else if (subtype == "coupledInductor") {
        ratios.assign(nsec, 1.0);
    } else {
        throw MasConversionError(MasErrorReason::MissingField, {"turnsRatios"}, "MAS DATASHEET: transformer entry of '" + name +
                                 "' states no turnsRatios for a " + std::to_string(nsec) +
                                 "-secondary winding");
    }

    // Leakage: forwarded per secondary for the emitter's K derivation. A stated couplingCoefficient
    // converts through the same relation the emitter inverts (Llk = Lp*(1-k^2)). Absent both, the part is
    // refused, LeakageMissing (ABT #3021, proposal §12.2 "leakage inductance; missing at DATASHEET ->
    // LeakageMissing"): at DATASHEET an unstated leakage is not k = 1. (REQUIREMENTS keeps k = 1, §5.2.)
    json leakage;
    if (nsec > 0) {
        if (e.contains("leakageInductance") && !e.at("leakageInductance").is_null()) {
            const double llk = PEAS::resolve_dimensional_values(e.at("leakageInductance"));
            leakage = json::array();
            for (size_t i = 0; i < nsec; ++i) leakage.push_back(json{{"nominal", llk}});
            out.leakageSource = LeakageSource::STATED_LEAKAGE_INDUCTANCE;
        } else if (e.contains("couplingCoefficient") && e.at("couplingCoefficient").is_number()) {
            const double k = e.at("couplingCoefficient").get<double>();
            if (!(k > 0.0 && k <= 1.0))
                throw MasConversionError(MasErrorReason::LeakageInvalid, {"couplingCoefficient"}, "MAS DATASHEET: couplingCoefficient " + std::to_string(k) +
                                         " of '" + name + "' outside (0, 1]");
            leakage = json::array();
            for (size_t i = 0; i < nsec; ++i) leakage.push_back(json{{"nominal", lp * (1.0 - k * k)}});
            out.leakageSource = LeakageSource::COUPLING_COEFFICIENT;
        } else {
            throw MasConversionError(MasErrorReason::LeakageMissing, {"leakageInductance"},
                                     "MAS DATASHEET: " + subtype + " entry of '" + name + "' states neither "
                                     "leakageInductance nor couplingCoefficient");
        }
    }

    dcr = winding_resistances(e, nsec, subtype, name);
    return make_magnetic_atom(lp, ratios, leakage);
}

json winding_net(const std::string& port, const std::string& comp, const std::string& pin) {
    json endpoints = json::array();
    endpoints.push_back(json{{"component", comp}, {"pin", pin}});
    endpoints.push_back(json{{"port", port}});
    return json{{"name", port}, {"endpoints", endpoints}};
}

} // namespace

json mas_to_cias(const json& peas, const PEAS::Fidelity& fidelity, const std::string& name,
                 std::optional<size_t> wiredSecondaries, const LeakageOf& leakageOf) {
    return mas_lower(peas, fidelity, name, wiredSecondaries, leakageOf).leaf;
}

MasLowering mas_lower(const json& peas, const PEAS::Fidelity& fidelity, const std::string& name,
                      std::optional<size_t> wiredSecondaries, const LeakageOf& leakageOf) {
    MasLowering out;
    using Origin = PEAS::Fidelity::Origin;

    // A bound catalogue record carries no inputs (catalogue records are not standalone PEAS documents): its
    // winding shape is the circuit's wiring (wiredSecondaries), and only its datasheet can model it.
    const bool hasRequirements = peas.contains("inputs") && peas.at("inputs").is_object()
                                 && peas.at("inputs").contains("designRequirements");
    if (!hasRequirements && !(fidelity.origin == Origin::DATASHEET && wiredSecondaries))
        throw MasConversionError(MasErrorReason::MissingField, {"inputs.designRequirements"},
                                 "MAS: inputs.designRequirements missing");

    // Winding terminals are the same regardless of fidelity: primary plus one winding per turns
    // ratio. (The turns ratios also tell the CIAS emitter how many subckt ports to wire.)
    std::vector<double> turnsRatios;
    if (hasRequirements) {
        const json& drj = peas.at("inputs").at("designRequirements");
        if (drj.contains("turnsRatios"))
            for (const auto& tr : drj.at("turnsRatios")) {
                // Resolve a dimensionWithTolerance entry (number or {nominal/minimum/maximum}).
                // Duty-ceiling turns ratios are emitted as {maximum}-only (no nominal), so the raw
                // .at("nominal")/.get<double>() path crashed on push-pull and any ceiling-marked ratio.
                if (tr.is_number()) { turnsRatios.push_back(tr.get<double>()); continue; }
                if (!tr.is_object()) continue;
                auto num = [&](const char* k) -> const json* {
                    return (tr.contains(k) && tr.at(k).is_number()) ? &tr.at(k) : nullptr; };
                if (const json* n = num("nominal")) turnsRatios.push_back(n->get<double>());
                else if (num("minimum") && num("maximum"))
                    turnsRatios.push_back((num("minimum")->get<double>() + num("maximum")->get<double>()) / 2.0);
                else if (const json* hi = num("maximum")) turnsRatios.push_back(hi->get<double>());
                else if (const json* lo = num("minimum")) turnsRatios.push_back(lo->get<double>());
            }
    }

    // The number of secondary windings: one per turns ratio of the requirements, else the circuit's wiring.
    const size_t nsec = hasRequirements ? turnsRatios.size() : *wiredSecondaries;

    // Ports + connections: primary (w0) plus one winding per secondary.
    json ports = json::array();
    json connections = json::array();
    const char* comp = "T";

    ports.push_back(json{{"name", "primary_start"}});
    ports.push_back(json{{"name", "primary_end"}});
    connections.push_back(winding_net("primary_start", comp, "primary_start"));
    connections.push_back(winding_net("primary_end",   comp, "primary_end"));

    for (size_t i = 0; i < nsec; ++i) {
        const std::string idx = std::to_string(i + 1);
        const std::string s = "secondary" + idx + "_start";
        const std::string e = "secondary" + idx + "_end";
        ports.push_back(json{{"name", s}});
        ports.push_back(json{{"name", e}});
        connections.push_back(winding_net(s, comp, s));
        connections.push_back(winding_net(e, comp, e));
    }

    // The single atom carries the magnetic model the CIAS emitter renders:
    //  - MKF_MODEL: the MKF-exported ngspice subcircuit (real Rdc + AC ladder + magnetizing L +
    //    leakage coupling, from CircuitSimulatorExporter), carried in the component's PEAS
    //    outputs.spiceSubcircuit by the bind step. (It used to be magnetic.modelOutputs, a key
    //    the MAS magnetic schema forbids; CIAS moved to outputs in ABT #947 and now refuses the
    //    old key, so reading and writing it here broke the whole MKF_MODEL path.) The emitter inlines the .subckt and instantiates
    //    X<...> with the winding terminals mapped to its P<i>+/- ports.
    //  - DATASHEET: a coupled-inductor (L + K) model from the bound catalog part's
    //    manufacturerInfo.datasheetInfo.electrical configuration entry.
    //  - REQUIREMENTS (ideal): a coupled-inductor (L + K) model from designRequirements.
    json atomData;
    std::vector<double> dcr;   // DATASHEET winding resistances (primary, secondary 1..n); empty = none stated
    if (fidelity.origin == Origin::MKF_MODEL) {
        if (!peas.contains("magnetic") || !peas.at("magnetic").is_object()
            || !peas.contains("outputs") || !peas.at("outputs").is_object()
            || !peas.at("outputs").contains("spiceSubcircuit"))
            throw MasConversionError(MasErrorReason::MissingField, {"outputs.spiceSubcircuit"}, "MAS MKF_MODEL: outputs.spiceSubcircuit missing "
                                     "(bind step must run MKF export_magnetic_as_subcircuit)");
        json ratios = json::array();
        for (double n : turnsRatios) ratios.push_back(json{{"nominal", n}});
        atomData["magnetic"] = json::object();
        atomData["outputs"]["spiceSubcircuit"] = peas.at("outputs").at("spiceSubcircuit");
        atomData["inputs"]["designRequirements"]["turnsRatios"] = ratios;
    } else if (fidelity.origin == Origin::DATASHEET) {
        if (!peas.contains("magnetic") || !peas.at("magnetic").is_object())
            throw MasConversionError(MasErrorReason::MissingField, {"magnetic"}, "MAS DATASHEET: 'magnetic' component missing from PEAS document");
        atomData = datasheet_atom(peas, nsec, name, dcr, leakageOf, out);
    } else {
        auto dr = peas.at("inputs").at("designRequirements").get<DesignRequirements>();
        const double lp = PEAS::resolve_dimensional_values(dr.get_magnetizing_inductance());
        // Leakage is FORWARDED verbatim (dimensionWithTolerance entries, one per secondary) — the
        // CIAS emitter derives each winding's K from it. Previously a scalar 'coupling' was written
        // here instead: not a MAS designRequirements field, and read by nothing (the specified
        // leakage silently became the emitter's near-ideal cap — e.g. the DAB useLeakageInductance
        // tank collapsed to K=0.999999). ABT #171.
        json leakage;
        const json& drj = peas.at("inputs").at("designRequirements");
        if (drj.contains("leakageInductance") && drj.at("leakageInductance").is_array()
            && !drj.at("leakageInductance").empty())
            leakage = drj.at("leakageInductance");
        atomData = make_magnetic_atom(lp, turnsRatios, leakage);
    }

    json components = json::array();
    components.push_back(json{{"name", comp}, {"data", atomData}});

    // DATASHEET winding resistance (Alf 2026-12-01): each stated dcResistances value becomes a series R between
    // the winding's start port and the winding: port <w>_start -> R<w> -> T.<w>_start.
    if (!dcr.empty()) {
        if (dcr.size() != nsec + 1)
            throw MasConversionError(MasErrorReason::DcResistanceCountMismatch, {"dcResistances"},
                                     "MAS: winding resistance count does not match the winding count");
        auto winding = [](size_t w) { return w == 0 ? std::string("primary") : "secondary" + std::to_string(w); };
        for (size_t w = 0; w <= nsec; ++w) {
            const std::string start = winding(w) + "_start";
            const std::string rname = w == 0 ? "Rpri" : "Rsec" + std::to_string(w);
            json r;
            r["resistor"] = json::object();
            r["inputs"]["designRequirements"]["resistance"]["nominal"] = dcr[w];
            components.push_back(json{{"name", rname}, {"data", r}});
            for (auto& c : connections)
                if (c.at("name") == start) {
                    c = json{{"name", start}, {"endpoints", json::array({
                        json{{"component", rname}, {"pin", "1"}}, json{{"port", start}}})}};
                }
            connections.push_back(json{{"name", start + "_dcr"}, {"endpoints", json::array({
                json{{"component", rname}, {"pin", "2"}}, json{{"component", comp}, {"pin", start}}})}});
        }
    }

    json leaf;
    leaf["name"] = name;
    leaf["ports"] = ports;
    leaf["components"] = components;
    leaf["connections"] = connections;
    out.leaf = std::move(leaf);
    return out;
}

} // namespace MAS
