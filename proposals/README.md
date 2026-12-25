# MAS Proposals (RFCs)

Design documents for non-trivial changes to the MAS specification.
Per `GOVERNANCE.md` §4, every MAJOR change starts here as a numbered RFC,
gets a 14-day comment period, and needs Working-Group super-majority
before any schema or code lands.

## Workflow

1. Copy `0000-template.md` (TBD) to `NNNN-short-slug.md`, where `NNNN`
   is the next free four-digit number.
2. Open a PR adding the file with **Status: Draft**.
3. Discuss on the PR. Material changes update the RFC text.
4. When the WG reaches super-majority, set **Status: Accepted** and
   merge.
5. Implementation lands in a *separate* PR that links back to the
   accepted RFC. On merge of the implementation, set **Status:
   Implemented** with the SemVer release that ships it.
6. RFCs that are abandoned move to **Status: Withdrawn** (kept for
   historical record).

## Index

| # | Title | Status | Target |
|---|-------|--------|--------|
| [0001](0001-units.md) | Normative SI units table | Draft | 0.2.0 |
| [0001 v1](0001-quantity-units.v1.md) | `Quantity` type wrapper (original) | Superseded | — |
| [0002](0002-conformance-classes.md) | Conformance classes (A / B / C) | Withdrawn (masConformance retired when the PEAS root was closed, 2026-07-02) | — |
| [0003](0003-irdi-identifiers.md) | IRDI identifiers via IEC CDD | **Implemented** | 0.2.0 |
| [0004](0004-temperature-kelvin.md) | Temperature in Kelvin everywhere | Withdrawn (MAS already uses Celsius consistently) | — |
| [0005](0005-permeability-variants.md) | Permeability variants (incremental, reversible) | **Implemented** | 0.2.0 |
| [0006](0006-topology-operating-point-deduplication.md) | Topology operating-point deduplication | Draft | 0.2.0 |
| [0007](0007-enum-casing-convention.md) | Enum value casing convention | Draft | 1.0.0 |
| [0008](0008-pollution-overvoltage-iec60664.md) | Pollution/overvoltage IEC 60664 alignment | Draft | 1.0.0 |
| [0009](0009-coordinate-system-cleanup.md) | Coordinate-system cleanup (polar / cylindrical) | **Implemented** | 0.2.0 |
| [0010](0010-peas-pinout-landpattern.md) | Adopt shared PEAS `pinout` / `landPattern` for finished magnetics | Draft | — |
| [0011](0011-data-provenance.md) | Machine-readable data provenance (adopt PEAS `provenance`) | Draft | 0.3.0 |
| [0012](0012-planar-pcb.md) | Native PCB (planar) manufacturing description: `group.pcb`, terminal details on `connection` | **Accepted** | 0.3.0 |
| [0013](0013-pin-assignment.md) | Lead-to-pin assignment: `connection.end` / `connection.parallel`, `pin.removable` | **Accepted** | 2.0.0 |
| [0014](0014-bobbin-dividers-and-toroid-base.md) | Multi-chamber bobbins (`dividers`, `numberChambers`) and the toroid `base` | **Accepted** | 2.0.0 |
| [0015](0015-magnetic-shunts.md) | Magnetic shunts as `magnetic.shunts[]` | **Accepted** | 2.0.0 |
| [0016](0016-lead-sleeving.md) | Lead sleeving: `connection.sleeve`, insulation-material `form` / `cti` (`leadCreepage` withdrawn 2026-09-13) | **Accepted** | 2.0.0 |
| [0017](0017-transformer-datasheet-saturation.md) | Saturation current on the datasheet `transformer` electrical variant | **Accepted** | 2.0.0 |
| [0019](0019-signed-datasheet-reactance.md) | Signed reactance in `magneticDatasheetReactancePoint` | **Accepted** | 2.7.0 |
| [0020](0020-core-fill-factor.md) | Fill factor of the core in `effectiveParameters` | **Accepted** | 2.8.0 |
| [0021](0021-coupled-inductor-datasheet-curves.md) | Inductance and impedance curves on the datasheet `coupledInductor` electrical variant | **Accepted** | 2.9.0 |
| [0022](0022-balun-datasheet-electrical.md) | Balun electrical variant (`subtype: "balun"`) in `magneticDatasheetInfo.electrical[]`, RF performance per band | **Accepted** | 2.10.0 |
| [0023](0023-formed-foil-terminals.md) | Foil ends formed into their own terminals: `connection.leadConductor` wording | **Implemented** | 2.10.0 |
| [0024](0024-datasheet-pinout-for-magnetics.md) | Datasheet pinout of finished magnetics: `mechanical.pinout` (PEAS `pin` + `windings[]` pairs), `part.windingNames`; supersedes the `pinout` half of 0010 for datasheet magnetics | **Accepted** | 2.11.0 |
| [0025](0025-adopt-peas-orderable-codes.md) | Adopt PEAS `manufacturerInfo.orderableCodes` (inherited through `allOf`, no MAS schema file change) | **Accepted** | 2.12.0 |
| [0026](0026-inductor-equivalent-circuit-model.md) | Inductor equivalent-circuit model variant (`subtype: "inductor"`) in `magneticDatasheetInfo.model`: `rs` + `lp` ‖ `rp` ‖ `cp` | **Implemented** | 3.2.0 |
