# MAS-RFC 0025 — Adopt PEAS `manufacturerInfo.orderableCodes`

- **Status:** Accepted (owner decision 2026-12-05, Alf, through the question widget: "Approve for MAS now")
- **Type:** Additive (inherited optional field; no MAS schema file changes)
- **Author:** Alfonso Martínez (drafted 2026-12-05 with Alf)
- **Created:** 2026-12-05
- **Depends on:** PEAS `utils.json` `manufacturerInfo.orderableCodes`, `orderableCode`, `packingKind` (landed with this RFC)

## Summary

PEAS gains an optional `manufacturerInfo.orderableCodes[]`: every orderable code the
manufacturer itself prints for this part other than `reference` (packing, reel-size, package or
grade variants listed under the same part, for example TI orderable part numbers under a generic
part number). Each entry is a closed object; only `code` is required, and `packing`
(`tape-and-reel`, `ammo-pack`, `tray`, `tube`, `bulk`), `quantity`, `package` and `status` are
written only when the manufacturer states them for that code.

MAS adopts the field as is. `magnetic.json#/properties/manufacturerInfo` extends PEAS
`manufacturerInfo` through `allOf` with `unevaluatedProperties: false`, so it inherits
`orderableCodes` with no MAS schema file change.

## Motivation

A finished magnetic is often orderable under several codes (reel sizes, packing variants)
that share one datasheet. TAS keeps one record per part, so those codes had nowhere to go:
`orderCode` holds a single string whose meaning varies by vendor, and `substitutesInfo` lists
other parts, not the same part. The full rationale, the rejected alternatives and the
consumer impact are in the PEAS change's proposal
(`TAS/docs/proposals/orderable_codes_2026-12-05/README.md`).

## Rules (from the PEAS definition)

- `code` is stored exactly as the manufacturer prints it; a hyphen can be identity.
- A code is listed only when this record's datasheet covers it; a code with different data is a
  separate part with its own record.
- Never derived from a suffix pattern, never a distributor's code (`cut-tape` is not a packing
  value for that reason).
- Evidence is one record-level `provenance[]` entry with
  `fields: ["manufacturerInfo.orderableCodes"]`, as for `substitutesInfo`.

## Compatibility

- Additive: every MAS document that validated before still validates. A document that carries
  `manufacturerInfo.orderableCodes` was rejected before (`unevaluatedProperties`) and is
  accepted now.
- Generated types: bindings that generate from `magnetic.json` resolve the PEAS
  `manufacturerInfo` and pick up the new optional array on their next regeneration.

## Alternatives considered

- **Widen `orderCode` to an array**: breaks typed consumers and every record that uses it.
- **Reuse `substitutesInfo`**: wrong meaning; a packing code is the same part, not a substitute.
- **A MAS-local field**: would duplicate a type shared by every family; shared types live in PEAS.
