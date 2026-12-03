# MAS-RFC 0023 — Foil ends formed into their own terminals: `connection.leadConductor` wording

- **Status:** Implemented (owner decision 2026-12-04, Alf: "just apply the change in MAS, commit and push it to main"; same change set)
- **Type:** Editorial (description text only; no structural schema change)
- **Author:** Alfonso Martínez (drafted 2026-12-03 with Alf)
- **Created:** 2026-12-03
- **Depends on:** RFC 0013 (lead-to-pin assignment), RFC 0012 (terminal details on `connection`)

## Summary

The description of `coil.json#/$defs/connection/properties/leadConductor` says that "a foil or
planar sheet is not routed out as its own lead". Some real transformers do exactly that: the
foil's own end is stamped or formed into the terminal, with no separate lead piece. This RFC
proposes one clause in that description so that such a design can be written in MAS without
its meaning contradicting the text. The schema's structure does not change.

## Motivation

A design pattern used for high turns ratios ("Shasta", from a practising transformer designer, 2026-12-02):
- a litz primary sized so that every turn sits in one layer;
- a one-turn copper foil secondary wound outside it;
- the foil's two ends stamped into rows of 2.54 mm pin-header pins that go straight into the
  PCB.

There is no lead conductor: the foil itself is the terminal. Henry (OpenMagnetics' design
engine) writes such an end today as:
- a `connection` with `type` PIN and `mounting` throughHole;
- a 2.54 mm pin-header `footprint` with floor(foil width / 2.54 mm) pins;
- no `leadConductor`.

Under the current wording, a reader takes an absent `leadConductor` on a foil winding to mean an
impossible design, or one with a missing lead.

## Proposed change

In `schemas/magnetic/coil.json`, `$defs/connection/properties/leadConductor/description`, change
the last sentence:

> Absent means the winding's own conductor is the lead, which is what a round, litz or
> rectangular wire is; a foil or planar sheet is not routed out as its own lead.

to:

> Absent means the winding's own conductor is the lead, which is what a round, litz or
> rectangular wire is; a foil or planar sheet is not routed out as its own lead, unless its end
> is stamped or formed into the terminal itself (for example foil ends stamped into pin-header
> pins).

## Compatibility

- Description text only: every document that validated before still validates, and no
  generated type changes.
- MKF: the geometric check for an unrouted foil end (Coil.cpp, foil end with no
  `leadConductor` that crosses outer layers) is unaffected. A formed end on the OUTERMOST
  winding crosses no other turns. Whether MKF should model the stamped section's resistance
  (`connection.length` already adds ohmic loss) is a follow-up for MKF, not for this RFC.

## Alternatives considered

- **A new `connectionType` (for example `STAMPED`)**: rejected for now. PIN with `mounting`
  throughHole and a pin-header `footprint` already says where and how it lands; what was missing
  is only that no separate lead exists.
- **Leave the text and document the pattern elsewhere**: the contradiction would stay in the
  normative description.

## Open questions for the Working Group

- Should a formed terminal carry its own cross-section (the stamped pin's), distinct from the
  foil's, for current-density checks?
