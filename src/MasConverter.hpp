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
    LeakageUnavailable,        // a common-mode choke states no leakage, and MKF is not reachable to compute it
    LeakageMappingUndefined,   // a common-mode choke states leakageInductance; its mapping is not defined yet
    DcResistanceCountMismatch  // dcResistances does not have one entry per winding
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
// DATASHEET winding resistance: every stated dcResistances entry is rendered as a series R in its winding
// (primary first, then secondary 1..n), so the leaf is then T + one R per winding.
nlohmann::json mas_to_cias(const nlohmann::json& peas,
                           const PEAS::Fidelity& fidelity,
                           const std::string& name = "transformer",
                           std::optional<size_t> wiredSecondaries = std::nullopt);

} // namespace MAS
