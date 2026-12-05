# MAS-RFC 0024 — Datasheet pinout for finished magnetic parts (pin, function, winding, end)

- **Status:** ACCEPTED 2026-12-05. Approved by Alf 2026-12-05, landed without the 72 h window at his
  instruction. Implemented in 2.11.0 (schema diff below applied unchanged; docs, fixtures, CHANGELOG). The C++
  checker and `MasConverter` mapping ("C++ reference binding impact") are not implemented yet.
- **Type:** Additive (non-breaking) schema change.
- **Author:** drafted 2026-12-05
- **Created:** 2026-12-05
- **Target:** next MINOR after RFC 0023 (MAS `VERSION` says 2.10.0 at drafting; RFC 0023 is approved and may land
  on or after 2026-12-08 as 2.11.0, so this would be 2.12.0, or the two ship together as 2.11.0). **Landed first, as 2.11.0** (2026-12-05): VERSION
  never goes backwards, so RFC 0023 takes the next MINOR after it (2.12.0).
- **Depends on:** **PEAS-RFC 0004** (`PEAS/proposals/0004-winding-terminal-pin-function.md`, accepted and landed
  2026-12-05 as PEAS f9d469b): the new
  `pinFunction` value `windingTerminal`, which must land in PEAS before or with this RFC. Otherwise PEAS
  `utils.json#/$defs/pin` and `pinFunction` as they are. Intra-MAS reference to the existing
  `coil.json#/$defs/connection/properties/end` enum (RFC 0013).
- **Supersedes:** **RFC 0023 §3** (`windingTerminals`), withdrawn before landing by Alf's decision of 2026-12-05;
  0023's text is amended accordingly. Also the `pinout` half of RFC 0010 (Draft) for datasheet magnetics; the
  `landPattern` half of RFC 0010 is untouched.

## Summary

Add an optional `pinout` to `magneticDatasheetInfo.mechanical`, built on the shared PEAS `pin` type (the same
type SAS, CAS, CTAS and AAS use), with one MAS extension: `windings[]`, a list of `(winding, end)` pairs that says
which datasheet winding a terminal belongs to and whether it is the dotted start, the finish or a tap. When the
sheet prints no polarity, the terminal's function is PEAS-RFC 0004's `windingTerminal` and the pair carries no
`end`. Add an optional `part.windingNames[]` holding the winding labels the sheet prints. Nothing else changes.

## Motivation

Twenty designators on nineteen catalogue transformers, common-mode chokes and coupled inductors used by the
digitised reference designs (`PSMA/refdesigns_work/pinmaps_2026-12-05/README.md`, "Unresolved 1": e.g.
MAXREFDES1276 T1, PMP10150 T1 and L2, PMP15002 T1 and L2, PMP20001 T1 and L2) have numbered pins, and MAS cannot
say which pin belongs to which winding, nor which end carries the dot.

- `magneticDatasheetInfo` has no pinout field at all, unlike the capacitor (`CAS mechanical.pinout`),
  semiconductor (`SAS datasheetInfo.mechanical.pinout`), controller (`CTAS pin`) and analog (`AAS pinout`)
  families, all of which `$ref` the PEAS `pin`/`pinout`.
- The only existing slot, `coil.functionalDescription[].connections[].pinName` (+ `end`, RFC 0013), hangs off a
  `winding` object that **requires** `numberTurns`, `numberParallels`, `isolationSide` and `wire`. A manufacturer
  pin table gives none of them (Würth sheets print turns *ratios*, not turns, and never the wire). Filling it from
  a datasheet means inventing four required values per winding.
- Catalogue state (`TAS/data/magnetics.ndjson`, 133,848 rows, counted 2026-12-05): rows with `"pinName"`: 0;
  rows with `"pinout"`: 0; rows with a `coil.functionalDescription`: 197.

Consumers:

1. **CIAS schematic viewer** (`cias_schematic/parts.py::_magnetic`): draws a transformer with dot convention. Today
   it can only do so when the brick names its pins `<winding>_start` / `<winding>_end`; a brick that uses the
   datasheet's numbers ("3", "5", "9") cannot be drawn.
2. **Kirchhoff / MAS `MasConverter`** (`MAS/src/MasConverter.cpp`): emits a magnetic leaf whose ports are
   `primary_start`, `primary_end`, `secondary{i}_start`, `secondary{i}_end`. A brick that wires the part by its
   datasheet pin numbers needs the map pin → (winding, end) to connect those ports.

## What datasheets print (evidence)

Read from manufacturer sheets already on disk (no new fetching):

| Part | Sheet | What the pin information is |
|---|---|---|
| Würth 750317622, SMT flyback transformer | `TAS/staging/vendor_pull/refdes_cov_wurth_magnetics_r4/750317622-1.png` | Schematic with numbered circles and polarity dots: PRI 3 (dot), tap 4, 5; AUX 1 (dot), 2; SEC 8+9 (dot), 6+7. Note "Customer to tie terminals 6+7 and 8+9 on PC board" (parallel terminals). Separate body mark: "DOT LOCATES TERM. #1" (an orientation dot, not polarity). DCR table order 3-5, 1-2, 9-6; turns ratios (3-5):(1-2), (3-5):(9-6), tap ratio (3-4):(4-5). |
| Würth 750316002, THT flyback transformer (quarantined, awaiting replacement) | same folder, `750316002-1.png` | PRI 3 (dot), tap 2, 1; SEC 5 (dot), 4; a stacked secondary 8 (dot) to 13+14 with 10+11 between: the 5 V output is 10+11 to 13+14, the 12.5 V output is 8 to 13+14. The DCR table lists 3-1, 5-4, 10-13 and 8-13 as four windings: terminals 13+14 end two of them, and 10+11 is the start of one and a tap of the other. |
| Würth 750318527, THT common-mode choke | same folder, `750318527-1.png` | 4 terminals; schematic dots at 1 and 3; windings 1-2 and 3-4 (DCR, inductance and turns ratio `(1-2):(3-4)` all stated per winding). |
| Coilcraft LPR6235 series, 1:N coupled inductor | `TAS/staging/cleanup/coilcraft_identity_1107/pdf/lpr6235.pdf` p. 2 | 4 SMT terminals; schematic L1 between 1 and 2 with the dot at 1, L2 between 4 and 3 with the dot at 4. Body mark "Dot indicates pin 1" (orientation, not polarity). Table columns L1 / L2 (DCR), turns ratio 1:N. |
| Coilcraft LPD5030, Würth WE-DD 744878 | text extractions under `TAS/staging/cleanup/multiconn_2026-10-22/evidence/` | Same pattern: four numbered terminals, two windings; the WE-DD sheet's legend reads "• Start of Winding", the Coilcraft one "Dot indicates pin 1". |

What this means for the design:

- Sheets give **pin designator → winding → polarity end**, plus taps, plus terminals tied in parallel. They give no
  turns, wires or layers.
- Two different dots exist. The **schematic dot** is polarity ("start of winding"). The **body dot** locates pin 1.
  Only the first is the `start` end.
- Winding labels are not unique (750316002 prints "SEC" three times), so a winding must be referenced by position,
  not by label.
- A terminal can belong to more than one datasheet winding (750316002 pins 10, 11, 13, 14), with different ends
  in each.
- Some sheets print no polarity mark at all; their terminals still belong to known windings. None of the sheets
  above is such a case, so the no-polarity example below is marked synthetic.
- No sheet I read prints a no-connect or mechanical-only terminal, but many transformer families have them, and the
  PEAS vocabulary (`noConnect`, `mechanical`, `shield`) covers them without extension. The NC example below is
  therefore marked synthetic.

## Proposed change

All in `schemas/magnetic.json`.

### 1. `magneticDatasheetMechanical.pinout` → `$defs/magneticDatasheetPinout`

An array (`minItems 1`) of `magneticDatasheetPin`. Each item is
`allOf [ PEAS pin, { windings }, four if/then couplings ]`, sealed with `unevaluatedProperties: false`. This is the
sanctioned extension idiom already used by AAS (`AAS/schemas/utils.json#/$defs/pinout`, which adds `outputStage`).

- `pin` (PEAS, required): designator as printed ("3", "M1").
- `name` (PEAS, optional): the label printed against that pin, verbatim ("NC", "SHIELD"). Most magnetic sheets print
  none.
- `function` (PEAS `pinFunction`, required). For magnetics the values used are `windingStart`, `windingEnd`, `tap`,
  `windingTerminal` (PEAS-RFC 0004), `shield`, `noConnect`, `doNotConnect`, `mechanical`, `ground`. `auxiliaryWinding` is a **controller** role (the
  IC pin that senses an auxiliary winding) and is not used for a magnetic's pins: an AUX winding's pins are
  `windingStart`/`windingEnd` with that winding's index.
- `windings` (MAS extension): array (`minItems 1`) of `magneticDatasheetPinWinding`
  `{ winding: integer >= 0, end: start | finish | tap }`, closed; `winding` required, `end` conditional (below).

Schema-enforced couplings:

1. a pin with `windings` must have `function` in {`windingStart`, `windingEnd`, `tap`, `windingTerminal`};
2. a pin whose `function` is one of those four must have `windings`;
3. with `windingStart`, `windingEnd` or `tap`, every pair must state `end`;
4. with `windingTerminal`, no pair may state `end`.

So `windingTerminal` with `end: "start"` is **rejected**. Reason: a pair with `end: start` says the polarity is
known, and then the pin's function must be the polarity-stating `windingStart`. Allowing both would give one fact
two spellings and break the rule that a pin's function is the summary of its ends. A tap is `tap` with
`end: "tap"` whether or not the sheet prints polarity, because being a tap does not depend on polarity.

### 2. `magneticDatasheetPart.windingNames`

Optional array (`minItems 1`) of non-empty strings: the winding labels as printed, in datasheet winding order.

### Winding reference: by index, not by name — why

- **Datasheet winding order already exists in MAS and is positional.** `dcResistances`, `ratedCurrents` and
  `turnsRatios` are per-winding arrays whose position is the winding (0 = the winding the ratios are referred
  to). RFC 0023's `tapRatios[].windingIndex` uses the same index. A name key would be a second, competing
  identity.
- **Labels are not unique** on real sheets (750316002: three "SEC"), so a name cannot be a key.
- **Labels are still kept**, once, in `part.windingNames`, for display; not repeated per pin.

Winding order is therefore defined as: the order of the per-winding arrays of the sheet's single-configuration
`electrical[]` entry, which is the order of the sheet's DCR table. For multi-configuration parts (series/parallel
entries, `electrical[].name` set) the pinout refers to the **physical** windings, i.e. the order of the
configuration whose per-winding arrays have `numberOfWindings` entries.

### `end` semantics: the polarity dot

`start` is the terminal the sheet's **schematic** marks with the polarity dot (or "start of winding"); `finish` is
the other end; `tap` is an intermediate terminal. The body/orientation dot ("dot locates term. #1") is not used.
The vocabulary is the existing `coil.json#/$defs/connection/properties/end`, referenced (not copied) so the two
cannot drift. A sheet that prints no polarity gives no start/finish: its end terminals are written with function
`windingTerminal` and pairs without `end` (Alf, 2026-12-05: "Terminal without polarity").

Known limit of the no-polarity case: when such a sheet ties several pins to one winding end, nothing in the data
says which of the end-less pins form one node, so the checker requires exactly two `windingTerminal` pins per
unpolarized winding (plus taps) and such a part cannot be stored until a grouping is defined. No sheet read for
this RFC has that combination.

### Exact schema diff (applied 2026-12-05)

Against `schemas/magnetic.json` at MAS `1a44c29` (2.10.0); the `windingTerminal` value it names comes from
PEAS-RFC 0004's diff to `PEAS/schemas/utils.json`. Additions only; produced by
re-serialising the file with the same 4-space indent (a no-op on the current file) after adding the four
definitions. Version bump, `CHANGELOG.md`, `docs/` and examples go in the same change at implementation.

```diff
--- a/schemas/magnetic.json
+++ b/schemas/magnetic.json
@@ -317,6 +317,15 @@
                         "double",
                         "reinforced"
                     ]
+                },
+                "windingNames": {
+                    "description": "Winding labels as the datasheet prints them (e.g. 'PRI', 'AUX', 'SEC', 'L1'), in datasheet winding order: the order of the per-winding arrays of electrical[] (dcResistances, ratedCurrents), position 0 being the winding turnsRatios are referred to. Labels need not be unique (a sheet may print 'SEC' twice); windings are referenced by position, never by label. When numberOfWindings is present the array has that length (validator rule, not expressible in JSON Schema).",
+                    "type": "array",
+                    "minItems": 1,
+                    "items": {
+                        "type": "string",
+                        "minLength": 1
+                    }
                 }
             },
             "additionalProperties": false
@@ -1388,6 +1397,10 @@
                 "weight": {
                     "description": "Body weight in kilograms.",
                     "$ref": "./utils.json#/$defs/dimensionWithTolerance"
+                },
+                "pinout": {
+                    "description": "Per-terminal map of the finished part as its datasheet prints it (MAS-RFC 0024): one entry per terminal, built on the shared PEAS pin (pin, name, function). Winding terminals additionally state which datasheet winding(s) they terminate and at which end. Configuration-independent: it describes the package, not a series/parallel wiring of it.",
+                    "$ref": "#/$defs/magneticDatasheetPinout"
                 }
             },
             "additionalProperties": false
@@ -1425,6 +1438,151 @@
                 "lp"
             ],
             "additionalProperties": false
+        },
+        "magneticDatasheetPinout": {
+            "title": "MagneticDatasheetPinout",
+            "description": "Datasheet pinout of a finished magnetic part (MAS-RFC 0024). Items extend the shared PEAS pin with 'windings' through the sanctioned allOf idiom, sealed with unevaluatedProperties:false. A winding terminal (function windingStart, windingEnd, tap or windingTerminal) must carry 'windings', and a pin carrying 'windings' must have one of those four functions. With windingStart, windingEnd or tap every (winding, end) pair states its end; with windingTerminal (no polarity printed) no pair does. Rules JSON Schema cannot express (unique pin designators; winding indices 0..N-1 with N = part.numberOfWindings when present; at least one start and one finish pin per winding; function equal to the summary of windings[].end; a winding is either polarized (start and finish terminals) or unpolarized (exactly two windingTerminal pins, plus any taps); agreement with coil.functionalDescription[].connections) are checked by the MAS reference binding (MAS-RFC 0024, Validation).",
+            "type": "array",
+            "minItems": 1,
+            "items": {
+                "$ref": "#/$defs/magneticDatasheetPin"
+            }
+        },
+        "magneticDatasheetPin": {
+            "title": "MagneticDatasheetPin",
+            "description": "One terminal of a finished magnetic part: the PEAS pin triple, plus the winding(s) it terminates.",
+            "allOf": [
+                {
+                    "$ref": "https://psma.com/peas/utils.json#/$defs/pin"
+                },
+                {
+                    "type": "object",
+                    "properties": {
+                        "windings": {
+                            "description": "The datasheet windings this terminal terminates, and at which end. Usually one entry; several when windings share a terminal (a stacked secondary whose sections share a return pin, a tap that is also the start of the next section). Several terminals with the same (winding, end) pair are one electrical node: a board must connect all of them (the sheet's 'tie 6+7').",
+                            "type": "array",
+                            "minItems": 1,
+                            "items": {
+                                "$ref": "#/$defs/magneticDatasheetPinWinding"
+                            }
+                        }
+                    }
+                },
+                {
+                    "if": {
+                        "required": [
+                            "windings"
+                        ]
+                    },
+                    "then": {
+                        "properties": {
+                            "function": {
+                                "enum": [
+                                    "windingStart",
+                                    "windingEnd",
+                                    "tap",
+                                    "windingTerminal"
+                                ]
+                            }
+                        }
+                    }
+                },
+                {
+                    "if": {
+                        "properties": {
+                            "function": {
+                                "enum": [
+                                    "windingStart",
+                                    "windingEnd",
+                                    "tap",
+                                    "windingTerminal"
+                                ]
+                            }
+                        },
+                        "required": [
+                            "function"
+                        ]
+                    },
+                    "then": {
+                        "required": [
+                            "windings"
+                        ]
+                    }
+                },
+                {
+                    "if": {
+                        "properties": {
+                            "function": {
+                                "enum": [
+                                    "windingStart",
+                                    "windingEnd",
+                                    "tap"
+                                ]
+                            }
+                        },
+                        "required": [
+                            "function"
+                        ]
+                    },
+                    "then": {
+                        "properties": {
+                            "windings": {
+                                "items": {
+                                    "required": [
+                                        "end"
+                                    ]
+                                }
+                            }
+                        }
+                    }
+                },
+                {
+                    "if": {
+                        "properties": {
+                            "function": {
+                                "const": "windingTerminal"
+                            }
+                        },
+                        "required": [
+                            "function"
+                        ]
+                    },
+                    "then": {
+                        "properties": {
+                            "windings": {
+                                "items": {
+                                    "not": {
+                                        "required": [
+                                            "end"
+                                        ]
+                                    }
+                                }
+                            }
+                        }
+                    }
+                }
+            ],
+            "unevaluatedProperties": false
+        },
+        "magneticDatasheetPinWinding": {
+            "title": "MagneticDatasheetPinWinding",
+            "description": "One (winding, end) pair of a magnetic terminal.",
+            "type": "object",
+            "properties": {
+                "winding": {
+                    "description": "0-based position of the winding in datasheet winding order (see part.windingNames).",
+                    "type": "integer",
+                    "minimum": 0
+                },
+                "end": {
+                    "description": "Which end of that winding the terminal is: start is the dot (polarity-marked) end as the datasheet's schematic prints it, finish the other end, tap an intermediate terminal. Same vocabulary as coil connection.end. Required when the pin's function is windingStart, windingEnd or tap; forbidden when it is windingTerminal (PEAS-RFC 0004: an end terminal of a winding whose datasheet prints no polarity mark), because then the sheet does not say which end is the start.",
+                    "$ref": "./magnetic/coil.json#/$defs/connection/properties/end"
+                }
+            },
+            "required": [
+                "winding"
+            ],
+            "additionalProperties": false
         }
     },
     "additionalProperties": false
```

## Relation to `coil.functionalDescription[].connections` (one truth)

They describe the same terminals at two levels: `connections[]` is the **design** level (a wound coil: which wire
end lands on which pin, with lengths, sleeves, parallels); `mechanical.pinout` is the **datasheet** level (what the
finished part's sheet promises). Rule:

1. **Exactly one of them is authored for a given magnetic; the other is derived.**
   - A catalogue part (record with `manufacturerInfo.datasheetInfo`): `pinout` is authored from the sheet. Any
     `connections[].pinName` / `end` in a coil model built for that part is derived from the pinout.
   - An MKF-designed magnetic (RFC 0013 pin assignment): `connections[]` is authored by MKF; a `pinout`, if MKF
     emits one, is derived from it (RFC 0013 §4 already says "derived, never authored twice").
2. **When both are present they must agree**, with `functionalDescription[i]` corresponding to datasheet winding
   `i`: for every connection of winding `i` that has `pinName = P` and `end = E`, the pinout has an entry with
   `pin = P` whose `windings[]` contains `{winding: i, end: E}`; and for every winding-terminal pin of the pinout
   referring to winding `i`, winding `i` has a connection naming that pin.
3. **A disagreement is an error.** The checker throws (see Validation); nothing is auto-repaired and neither side
   "wins" silently.

## Relation to RFC 0023 (`windingTerminals`): superseded

RFC 0023 §3 proposed `magneticDatasheetInfo.windingTerminals[]` (per winding: `name`, `startPins[]`, `endPins[]`,
`tapPins[]`): the same fact as this RFC's `windings[]` pairs, seen winding-first. Alf decided on 2026-12-05 to drop
it and keep this RFC, so the fact has one home. RFC 0023's text is amended (§3 marked withdrawn; §1, §2, §4
unchanged). Its winding labels live in `part.windingNames`; its `tapRatios[].windingIndex` (§2) uses the same
datasheet winding order as `windings[].winding` here. A winding-first view, if a consumer wants one, is computed
from `pinout` by a binding helper, never stored.

## Examples

Each `pinout` below validates against patched **scratch copies** of `magnetic.json` (the diff above) and
PEAS `utils.json` (PEAS-RFC 0004) with the full sibling registry, and three of them were also inserted into the live catalogue record and the whole record
re-validated against `magnetic.json`: 0 errors before, 0 after.

### A. Two-winding-plus-aux flyback transformer with a tap and parallel terminals — Würth 750317622

```json
"part": { "numberOfWindings": 3, "windingNames": ["PRI", "AUX", "SEC"] },
"mechanical": { "pinout": [
  { "pin": "1", "function": "windingStart", "windings": [{ "winding": 1, "end": "start" }] },
  { "pin": "2", "function": "windingEnd",   "windings": [{ "winding": 1, "end": "finish" }] },
  { "pin": "3", "function": "windingStart", "windings": [{ "winding": 0, "end": "start" }] },
  { "pin": "4", "function": "tap",          "windings": [{ "winding": 0, "end": "tap" }] },
  { "pin": "5", "function": "windingEnd",   "windings": [{ "winding": 0, "end": "finish" }] },
  { "pin": "6", "function": "windingEnd",   "windings": [{ "winding": 2, "end": "finish" }] },
  { "pin": "7", "function": "windingEnd",   "windings": [{ "winding": 2, "end": "finish" }] },
  { "pin": "8", "function": "windingStart", "windings": [{ "winding": 2, "end": "start" }] },
  { "pin": "9", "function": "windingStart", "windings": [{ "winding": 2, "end": "start" }] }
] }
```

Pins 6+7 and 8+9 carry the same pair: one node each, which the board must tie (the sheet's note).

### B. Common-mode choke — Würth 750318527

```json
"part": { "numberOfWindings": 2 },
"mechanical": { "pinout": [
  { "pin": "1", "function": "windingStart", "windings": [{ "winding": 0, "end": "start" }] },
  { "pin": "2", "function": "windingEnd",   "windings": [{ "winding": 0, "end": "finish" }] },
  { "pin": "3", "function": "windingStart", "windings": [{ "winding": 1, "end": "start" }] },
  { "pin": "4", "function": "windingEnd",   "windings": [{ "winding": 1, "end": "finish" }] }
] }
```

### C. Coupled inductor — Coilcraft LPR6235-253PMR

```json
"part": { "windingNames": ["L1", "L2"] },
"mechanical": { "pinout": [
  { "pin": "1", "function": "windingStart", "windings": [{ "winding": 0, "end": "start" }] },
  { "pin": "2", "function": "windingEnd",   "windings": [{ "winding": 0, "end": "finish" }] },
  { "pin": "4", "function": "windingStart", "windings": [{ "winding": 1, "end": "start" }] },
  { "pin": "3", "function": "windingEnd",   "windings": [{ "winding": 1, "end": "finish" }] }
] }
```

### D. Terminals shared by two datasheet windings — Würth 750316002

```json
"part": { "numberOfWindings": 4, "windingNames": ["PRI", "SEC", "SEC", "SEC"] },
"mechanical": { "pinout": [
  { "pin": "3",  "function": "windingStart", "windings": [{ "winding": 0, "end": "start" }] },
  { "pin": "2",  "function": "tap",          "windings": [{ "winding": 0, "end": "tap" }] },
  { "pin": "1",  "function": "windingEnd",   "windings": [{ "winding": 0, "end": "finish" }] },
  { "pin": "5",  "function": "windingStart", "windings": [{ "winding": 1, "end": "start" }] },
  { "pin": "4",  "function": "windingEnd",   "windings": [{ "winding": 1, "end": "finish" }] },
  { "pin": "8",  "function": "windingStart", "windings": [{ "winding": 3, "end": "start" }] },
  { "pin": "10", "function": "tap",          "windings": [{ "winding": 2, "end": "start" }, { "winding": 3, "end": "tap" }] },
  { "pin": "11", "function": "tap",          "windings": [{ "winding": 2, "end": "start" }, { "winding": 3, "end": "tap" }] },
  { "pin": "13", "function": "windingEnd",   "windings": [{ "winding": 2, "end": "finish" }, { "winding": 3, "end": "finish" }] },
  { "pin": "14", "function": "windingEnd",   "windings": [{ "winding": 2, "end": "finish" }, { "winding": 3, "end": "finish" }] }
] }
```

Winding order follows the sheet's DCR table (3-1, 5-4, 10-13, 8-13). Pin 10's `function` is `tap` because its
ends are mixed (see the summary rule below).

### E. Parallel pins, NC, shield and mechanical terminals — SYNTHETIC (not a catalogue part)

Illustrates vocabulary no sheet read for this RFC happened to print. It is not data and must not be stored.

```json
"part": { "numberOfWindings": 2, "windingNames": ["PRI", "SEC"] },
"mechanical": { "pinout": [
  { "pin": "1",  "function": "windingStart", "windings": [{ "winding": 0, "end": "start" }] },
  { "pin": "2",  "name": "NC", "function": "noConnect" },
  { "pin": "3",  "function": "windingEnd",   "windings": [{ "winding": 0, "end": "finish" }] },
  { "pin": "4",  "name": "SHIELD", "function": "shield" },
  { "pin": "5",  "function": "windingStart", "windings": [{ "winding": 1, "end": "start" }] },
  { "pin": "6",  "function": "windingStart", "windings": [{ "winding": 1, "end": "start" }] },
  { "pin": "7",  "function": "windingEnd",   "windings": [{ "winding": 1, "end": "finish" }] },
  { "pin": "8",  "function": "windingEnd",   "windings": [{ "winding": 1, "end": "finish" }] },
  { "pin": "M1", "function": "mechanical" },
  { "pin": "M2", "function": "mechanical" }
] }
```

### F. A winding with no polarity mark — SYNTHETIC (not a catalogue part)

Illustrates the PEAS-RFC 0004 value; not data. Winding 0 is tapped, winding 1 is not.

```json
"part": { "numberOfWindings": 2, "windingNames": ["W1", "W2"] },
"mechanical": { "pinout": [
  { "pin": "1", "function": "windingTerminal", "windings": [{ "winding": 0 }] },
  { "pin": "2", "function": "tap",             "windings": [{ "winding": 0, "end": "tap" }] },
  { "pin": "3", "function": "windingTerminal", "windings": [{ "winding": 0 }] },
  { "pin": "4", "function": "windingTerminal", "windings": [{ "winding": 1 }] },
  { "pin": "5", "function": "windingTerminal", "windings": [{ "winding": 1 }] }
] }
```

Against the current (unpatched) PEAS `utils.json` this example fails with 8 errors, so this RFC cannot land before
PEAS-RFC 0004.

## Validation

### In JSON Schema (proved on the scratch copies)

Rejected, each verified with the patched copies. Revert checks: with if/then 1-2 removed, the first three rows
are wrongly accepted; with if/then 3-4 removed, the eight `end` rows are wrongly accepted. So the couplings are
what rejects them.

| Case | Rejected by |
|---|---|
| `{"pin":"1","function":"windingStart"}` (winding function, no `windings`) | if/then 2 |
| `{"pin":"1","function":"noConnect","windings":[...]}` | if/then 1 |
| `{"pin":"1","function":"auxiliaryWinding","windings":[...]}` | if/then 1 |
| `windingTerminal` with no `windings` | if/then 2 |
| `windingStart`, `windingEnd` or `tap` with a pair lacking `end` | if/then 3 |
| `windingTerminal` with `end` `start`, `finish` or `tap` | if/then 4 |
| a pin whose pairs mix with-`end` and without-`end` (under `windingTerminal` or `windingStart`) | if/then 3 / 4 |
| `end: "dot"`; `winding: -1`; `winding: "PRI"` | `magneticDatasheetPinWinding` |
| extra key on a pair (`parallel`) or on a pin (`dot`) | `additionalProperties` / `unevaluatedProperties` |
| `windings: []`; `pinout: []`; pin without `pin`; `function: "primary"` | `minItems` / PEAS `pin` |
| `windingNames: []`; `windingNames: [""]` | `minItems` / `minLength` |

Still accepted: a `mechanical` object without `pinout`, and every existing record (the three live records above
validate unchanged).

### Outside JSON Schema (rules a checker must run)

| Code | Rule |
|---|---|
| `DUPLICATE_PIN` | `pin` designators are unique within a pinout. |
| `WINDING_INDEX_OUT_OF_RANGE` | indices used are exactly 0..N-1; N = `part.numberOfWindings` when present. |
| `WINDING_NAMES_LENGTH` | `len(windingNames)` = N when both are known. |
| `WINDING_WITHOUT_START` / `WINDING_WITHOUT_FINISH` | every polarized winding has at least one `start` and one `finish` terminal. |
| `WINDING_POLARITY_PARTIAL` | a winding is either polarized (only `start`/`finish`/`tap` ends) or unpolarized (only `windingTerminal` ends plus `tap`), never both. |
| `UNPOLARIZED_WINDING_TERMINAL_COUNT` | an unpolarized winding has exactly two `windingTerminal` pins (see the known limit above). |
| `FUNCTION_DISAGREES_WITH_WINDINGS` | `function` is the summary of the pin's ends: all `start` → `windingStart`; all `finish` → `windingEnd`; any `tap` or mixed ends → `tap`; no ends → `windingTerminal` (the last case is also enforced by the schema). |
| `CONNECTION_DISAGREES` | the agreement rule with `coil.functionalDescription[].connections` above. |

**Where:** one C++ implementation in the MAS reference binding (`MAS/src/`, e.g.
`MAS::check_datasheet_pinout(const json&)`) that throws a `MAS::PinoutError` carrying the code above as an enum
(callers switch on the enum, never on message text). Called by `MasConverter` before it uses a pinout, and by the
TAS ingest/edit gates on catalogue magnetics (finished parts live in `TAS/data`, not `MAS/data`, so MAS's own
`validate-db.py` never sees one). No second implementation (no Python twin, no Blade Runner copy).
*Coordinator default, Alf may override.*

## Migration

None. Both fields are optional; no existing document changes validity; no data is rewritten. Filling is a
per-part sheet read, starting with the 19 reference-design parts (8 of the 19 are in the catalogue today; the 11
missing parts need adding first). Parts whose sheets print no polarity get `windingTerminal` pins.

## C++ reference binding impact

- **Generated (`MAS.hpp`, quicktype):** new classes `MagneticDatasheetPin` (`pin`, `name`, `function`, `polarity`,
  `windings`) and `MagneticDatasheetPinWinding` (`winding` int64, `end` as `std::optional<End>`, since it is
  absent for `windingTerminal`); `Mechanical` gains
  `std::optional<std::vector<MagneticDatasheetPin>> pinout`; `Part` gains
  `std::optional<std::vector<std::string>> winding_names`. The PEAS `pinFunction` enum (about 110 values) enters
  `MAS.hpp` for the first time, including PEAS-RFC 0004's `WINDING_TERMINAL`. The `title`s are set so that the new classes do not collide with the bobbin's
  existing `Pin`/`Pinout` classes. `end` is a `$ref` to the existing enum, so quicktype should reuse the current
  `End` type rather than mint a second one. **Not verified:** I could not regenerate `MAS.hpp` in a scratch copy;
  the quicktype command in `MAS/BUILD.md` names `./schemas/inputs/operatingPointExcitation.json`, which does not
  exist, and once that is removed it stops on an unresolved cross-repo `$ref` from `outputs.json`
  (`insulationCoordination`). Regenerate with the real pipeline at implementation and check the class names.
- **Hand-written:** `check_datasheet_pinout` + `PinoutError`/`PinoutIssue` enum and Catch2 tests (the six
  examples, the negative table, and a revert check on each rule). `MasConverter`: when the bound part carries a
  pinout, map each leaf port (`primary_start`, …, `secondary{i}_end`) to its datasheet pin designators (several
  for tied terminals), so a brick that wires the part by pin number connects to the right winding end; throw if
  a brick pin names a designator the pinout lacks. For an unpolarized winding the converter must not invent which
  terminal is `_start`: it throws unless the brick itself fixes the orientation.
- **MKF:** no code change required (optional members). Its vendored `MAS.hpp` picks the members up on its next
  regeneration.

## Dependency direction and conventions

- MAS → PEAS only (`pin`, `pinFunction`, the shared types); intra-MAS `$ref` to `coil.json`. No module → module
  edge. The one PEAS change (`windingTerminal`) is its own RFC, PEAS-RFC 0004, and lands first.
- Closed objects: the pair is `additionalProperties: false`; the pin is an allOf over the PEAS mixin sealed with
  top-level `unevaluatedProperties: false` (never `additionalProperties` on an allOf branch).
- No local pin vocabulary: the only enums added are subsets of PEAS values inside the if/thens. PEAS's
  `test_no_module_local_pinout_or_landpattern` / `..._pin_function_vocabulary` guards exclude MAS today; run
  against the patched copy they report no offender, so MAS can be added to the guard list after this lands (a
  PEAS test change, follow-up).
- Seed-friendly: nothing new is required at any level.

## Classification

**MINOR** under `GOVERNANCE.md` §4 and the `CHANGELOG.md` rules: backwards-compatible addition of new optional
fields; no field removed or renamed, no constraint on existing data tightened, no enum changed. Lazy consensus on
the PR, mergeable after 72 h without unresolved objection (*coordinator default, Alf may override*). Withdrawing
RFC 0023 §3 removes a field that was never released, which is not a breaking change either. PEAS-RFC 0004 is
likewise MINOR.

## Decisions (2026-12-05)

1. **RFC 0023 overlap** (Alf): drop RFC 0023 §3 `windingTerminals`, keep this RFC. Done in 0023's text.
2. **Winding reference** (Alf): by 0-based index in datasheet winding order, labels once in `part.windingNames[]`.
3. **Sheets with no polarity dot** (Alf: "Terminal without polarity"): new PEAS `pinFunction` value
   `windingTerminal` (PEAS-RFC 0004); `end` becomes optional: **required** with `windingStart`/`windingEnd`/`tap`,
   **forbidden** with `windingTerminal`. The decision left open whether a `windingTerminal` pin may still
   carry an `end`; this draft rejects it (reason under "Proposed change", coupling rules). Alf may override.
4. **Where the semantic checker runs:** one C++ checker in MAS, called by `MasConverter` and the TAS gates.
   *Coordinator default, Alf may override.*
5. **Board-tied terminals:** implicit, as several pins with the same `(winding, end)`; no flag.
   *Coordinator default, Alf may override.*
6. **Route:** MINOR with 72 h lazy consensus. *Coordinator default, Alf may override.*

## Open point

- Unpolarized windings whose sheet ties several pins to one end (the known limit under "`end` semantics") cannot be
  stored. Raise it if such a sheet turns up; none has so far.
