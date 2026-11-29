# MAS-RFC 0022 — Balun electrical variant in `magneticDatasheetInfo.electrical[]`

- **Status:** Accepted (owner decision 2026-11-29, approved by Alf; implementation in the same change set, MAS 2.10.0). Open questions resolved with the recommended options: LTCC / thin-film baluns belong in MAS (`construction` says which), and `phaseBalance` is in degrees as printed.
- **Type:** Additive (non-breaking) schema change.
- **Author:** drafted 2026-11-29
- **Created:** 2026-11-29
- **Depends on:** three shared PEAS types, `rfBandBase`, `rfAttenuationPoint` and `rfPowerRating`
  (proposal `TAS/docs/proposals/2026-11-29-peas-rf-band.md`). If PEAS does not take them, see
  *Alternative B*.

## Summary

MAS has no place for what a balun datasheet prints. Baluns are stored today as `subtype: transformer` with
an empty electrical entry (`[{"subtype": "transformer"}]`). Their frequency range, port impedances,
insertion loss, return loss, amplitude and phase balance, CMRR and power rating go into the free-text
`part.description` or are dropped. This RFC adds a sixth closed electrical variant, `subtype: "balun"`. It
states RF performance **per frequency band**, because that is how the datasheets print it.

## Evidence

The catalogue holds 115 balun records, every one with an empty `transformer` entry: 49 TTM Xinger, 45 iNRCORE,
18 Murata DXP/DXW/LDB and 3 Walsin. The 2026-11-27 distributor cross-reference has 541 more baluns waiting
for this RFC. They are not loaded because there is no slot for their data: 96 TDK HHM, 82 Johanson, Murata
LDB/DX, 44 MACOM, 40 Pulse, 34 ST. Reports: `TAS/staging/vendor_pull/xr_johanson_1127`,
`xr_asia_1127` and `xr_delta_1127`.

What the sheets print (all read from the maker's own document):

| Field | TTM BD0810J50200AHF | TTM B0430J50100AHF | Murata DXW21BN7511TL08 | Murata LDB181G7AAAEA044 |
|---|---|---|---|---|
| Frequency | 800-1000 MHz | 400-2500 and 2501-3000 MHz (two columns) | 50-1800 MHz | — |
| Port impedances | 50 Ω unbal. / 200 Ω bal. | 50 / 100 Ω | 75 / 75 Ω | 50 / 50 Ω (differential) |
| Insertion loss | 0.7 typ, 1.0 max dB | 1.7/3.0 and 2.6/4.0 dB | 1.0 / 1.2 / 2.5 dB max over three sub-bands | — |
| Return loss | 14.5 min, 19 typ dB | 8.4/10.3 and 7/7.3 dB | — | — |
| Amplitude balance | 0.6 typ, 1.1 max dB | 0.7/1.4 dB | — | — |
| Phase balance | 5.9 typ, 8.0 max ° | 7/12 ° | — | — |
| CMRR | 24.6 dB typ | 25 dB | 20 dB min | — |
| Power | 2 W @85 °C, 1.2 W @105 °C | 0.4 W @85 °C | 27 dBm | — |
| DC | "GND / DC feed" pin; "input to output DC isolation" | — | 20 Vdc rated, 50 Vdc withstanding, DCR 0.77 Ω typ, IR 10 MΩ min | — |

Two things the variant must handle:

- **Values vary by sub-band.** TTM prints a separate column for each band and Murata prints values per
  sub-range. One scalar per quantity would lose that.
- **Most baluns are not wound.** LTCC and thin-film baluns (Murata LDB, TDK HHM, Johanson, TTM Xinger) have no
  inductance or turns ratio to print. The `transformer` variant is built around those two quantities. The RF
  fields mean nothing on a flyback transformer, and inductance means nothing on an LTCC balun.

## Why a new variant, not a transformer extension

- `electrical[]` is already a closed `oneOf` keyed on `subtype`. A new branch keeps that idiom and the
  pinned discriminator.
- Consumers (Kelvin's substitution gate, the TAS quality scorer) branch on `subtype`. With its own subtype,
  a balun is never offered as a substitute for a power transformer, and it is scored on its own fields.
- Adding about 15 optional RF fields to `transformer` would make every power transformer "incomplete" on
  fields it can never have.

## Change

### 1. `schemas/utils.json`: aliases (the existing PEAS-alias convention)

```json
"rfBandBase":         { "$ref": "https://psma.com/peas/utils.json#/$defs/rfBandBase" },
"rfAttenuationPoint": { "$ref": "https://psma.com/peas/utils.json#/$defs/rfAttenuationPoint" },
"rfPowerRating":      { "$ref": "https://psma.com/peas/utils.json#/$defs/rfPowerRating" }
```

### 2. `schemas/magnetic.json`: add a branch to `magneticDatasheetInfo.properties.electrical.items.oneOf`

```json
{ "$ref": "#/$defs/magneticDatasheetBalunElectrical" }
```

### 3. `schemas/magnetic.json`: new `$defs`

```json
"magneticDatasheetBalunElectrical": {
    "title": "MagneticDatasheetBalunElectrical",
    "description": "Datasheet electrical characteristics of a balun (unbalanced-to-balanced transformer): wire-wound, transmission-line, multilayer-ceramic (LTCC) or thin-film. RF performance is stated per frequency band in bands[], one entry per column or sub-range of the datasheet table.",
    "type": "object",
    "properties": {
        "subtype": { "description": "Discriminator selecting this electrical variant.", "const": "balun" },
        "name": { "description": "Label of this connection configuration as given in the datasheet. Omit for a part with a single configuration.", "type": "string" },
        "construction": {
            "description": "How the balun is built. 'wireWound' = windings on a ferrite core; 'transmissionLine' = coaxial or printed coupled lines (Guanella / Marchand); 'multilayerCeramic' = LTCC or multilayer LC network; 'thinFilm' = thin-film on a substrate or silicon (IPD).",
            "type": "string",
            "enum": ["wireWound", "transmissionLine", "multilayerCeramic", "thinFilm"]
        },
        "unbalancedImpedance": { "description": "Nominal unbalanced (single-ended) port impedance, in ohms.", "type": "number", "exclusiveMinimum": 0 },
        "balancedImpedance": { "description": "Nominal balanced port impedance, in ohms, measured differentially across the two balanced terminals (a sheet printing '2 x 50 Ω' states 100).", "type": "number", "exclusiveMinimum": 0 },
        "impedanceRatio": { "description": "Balanced / unbalanced impedance ratio, dimensionless (a '1:4' balun is 4). Only for a sheet that prints the ratio and not the port impedances. Never derived from the two fields above.", "type": "number", "exclusiveMinimum": 0 },
        "bands": { "description": "RF performance per frequency band, as printed.", "type": "array", "minItems": 1, "items": { "$ref": "#/$defs/magneticDatasheetBalunBand" } },
        "powerRatings": { "description": "RF power handling, one entry per printed temperature / signal condition.", "type": "array", "items": { "$ref": "./utils.json#/$defs/rfPowerRating" } },
        "dcCurrents": { "description": "Maximum DC current per port, when printed (DC-feed / centre-tap baluns).", "type": "array", "items": { "$ref": "#/$defs/magneticDatasheetBalunDcCurrent" } },
        "dcResistances": { "description": "DC resistance per winding or port path, as printed.", "type": "array", "items": { "$ref": "./utils.json#/$defs/dimensionWithTolerance" } },
        "ratedVoltageDC": { "description": "Rated DC voltage, in V.", "type": "number", "minimum": 0 },
        "withstandingVoltageDC": { "description": "DC withstanding (dielectric test) voltage, in V.", "type": "number", "minimum": 0 },
        "insulationResistance": { "description": "Minimum insulation resistance, in ohms.", "type": "number", "minimum": 0 },
        "dcIsolated": { "description": "True when the sheet states there is no DC path between the unbalanced and balanced ports.", "type": "boolean" },
        "dcFeed": { "description": "True when the sheet names a DC-feed / centre-tap terminal for biasing the balanced side.", "type": "boolean" }
    },
    "required": ["subtype"],
    "additionalProperties": false
},
"magneticDatasheetBalunBand": {
    "title": "MagneticDatasheetBalunBand",
    "description": "One frequency band of a balun datasheet: the PEAS rfBandBase (frequency edges, insertion loss, return loss, VSWR) plus balun balance and rejection. insertionLoss is stored as printed: the excess loss over the ideal power split, which is how every sheet read for this RFC prints it.",
    "allOf": [
        { "$ref": "./utils.json#/$defs/rfBandBase" },
        {
            "type": "object",
            "properties": {
                "amplitudeBalance": { "description": "Amplitude imbalance between the two balanced outputs, in dB (magnitude).", "$ref": "./utils.json#/$defs/dimensionWithTolerance" },
                "phaseBalance": { "description": "Phase imbalance: deviation of the balanced outputs from 180 degrees, in degrees (magnitude).", "$ref": "./utils.json#/$defs/dimensionWithTolerance" },
                "commonModeRejection": { "description": "Common-mode rejection ratio (CMRR), in dB.", "$ref": "./utils.json#/$defs/dimensionWithTolerance" },
                "attenuationPoints": { "description": "Out-of-band attenuation rows of a balun-filter combination.", "type": "array", "items": { "$ref": "./utils.json#/$defs/rfAttenuationPoint" } }
            }
        }
    ],
    "unevaluatedProperties": false
},
"magneticDatasheetBalunDcCurrent": {
    "title": "MagneticDatasheetBalunDcCurrent",
    "type": "object",
    "properties": {
        "port": { "type": "string", "enum": ["unbalanced", "balanced", "centerTap"] },
        "current": { "description": "Maximum DC current, in A.", "type": "number", "exclusiveMinimum": 0 }
    },
    "required": ["port", "current"],
    "additionalProperties": false
}
```

Like every other variant, only `subtype` is required, so a seed or a partly sourced record still validates.

### Alternative B (if PEAS does not take the shared types)

`magneticDatasheetBalunBand` becomes a closed MAS-local object holding `name`, `frequency`, `insertionLoss`,
`returnLoss` and `vswr` inline, and `rfPowerRating` / `rfAttenuationPoint` become MAS-local copies. The
shapes are the same, but the definitions are duplicated across modules, which the dependency rule forbids.
Not recommended.

## Docs text (`docs/schema.md`, new subsection "Datasheet electrical variants → balun")

> **`balun`.** An unbalanced-to-balanced transformer, whether wire-wound, transmission-line, LTCC or
> thin-film. `construction` says which. `unbalancedImpedance` and `balancedImpedance` are the nominal port
> impedances in Ω, with the balanced side taken differentially (a sheet printing "2 x 50 Ω" states 100).
> `impedanceRatio` is only for a sheet that prints just the ratio. `bands[]` has one entry per column or
> sub-range of the datasheet table. Each entry gives the band edges in `frequency` and the printed min/typ/max
> of `insertionLoss`, `returnLoss` or `vswr`, `amplitudeBalance` (dB), `phaseBalance` (degrees from 180°),
> `commonModeRejection` (dB) and, for balun-filters, `attenuationPoints`. Loss and rejection figures are
> positive dB, and `insertionLoss` is the excess loss over the ideal split, as printed. `powerRatings` holds
> the power in W per printed temperature (dBm is converted). The DC block holds `dcCurrents`,
> `dcResistances`, `ratedVoltageDC`, `withstandingVoltageDC` and `insulationResistance`. `dcIsolated` and
> `dcFeed` record the DC-path statements. See MAS-RFC 0022.

## Worked example: TTM BD0810J50200AHF

The values come from the TTM datasheet (`cdn.ttm.com/.../BD0810J50200AHF.pdf`, read 2026-11-27).

```json
{"magnetic": {"manufacturerInfo": {
  "name": "TTM Technologies", "reference": "BD0810J50200AHF",
  "datasheetUrl": "https://cdn.ttm.com/repository/products/wireless-xinger/balun-transformers/BD0810J50200AHF/BD0810J50200AHF.pdf",
  "datasheetInfo": {
    "part": {"partNumber": "BD0810J50200AHF", "caseCode": "0805",
             "description": "Ultra Low Profile 0805 Balun 50Ω to 200Ω Balanced"},
    "electrical": [{
      "subtype": "balun",
      "construction": "multilayerCeramic",
      "unbalancedImpedance": 50,
      "balancedImpedance": 200,
      "bands": [{
        "frequency": {"minimum": 8.0e8, "maximum": 1.0e9},
        "returnLoss": {"minimum": 14.5, "nominal": 19},
        "insertionLoss": {"nominal": 0.7, "maximum": 1.0},
        "amplitudeBalance": {"nominal": 0.6, "maximum": 1.1},
        "phaseBalance": {"nominal": 5.9, "maximum": 8.0},
        "commonModeRejection": {"nominal": 24.6}
      }],
      "powerRatings": [{"power": 2.0, "temperature": 85}, {"power": 1.2, "temperature": 105}],
      "dcIsolated": true,
      "dcFeed": true
    }],
    "mechanical": {"height": {"nominal": 0.0007}, "mounting": "smt"},
    "thermal": {"operatingTemperature": {"minimum": -55, "maximum": 105}}
  }}}}
```

Provenance is left out of the example for brevity. A live record keeps its existing `provenance[]` entry,
with the new field paths added to `fields`.

`construction: multilayerCeramic` is an assumption made for this example: the TTM sheet calls the part a
"sub-miniature transformer" and does not name the technology. A live record leaves `construction` out
unless the sheet says it.

## Compatibility

Additive. Every document valid today stays valid. Generated bindings gain one variant struct and two helper
structs. Consumers that switch on `subtype` see a new value and must ignore it or handle it, as for any new
variant.

## Follow-up (data, after acceptance)

1. Re-subtype the 115 live balun records from `transformer` to `balun`. Fill fields only from each record's
   cited document: Murata's description text already carries the values, and TTM's sheets are on disk.
2. Load the waiting baluns (Johanson, TDK, Murata, MACOM, …) through the normal gate.
3. TAS `scripts/metrics_spec.json`, under `magnetics.fields`, scored `when electrical[].subtype = balun`:
   `electrical[].bands[].frequency`, `electrical[].unbalancedImpedance|electrical[].impedanceRatio`,
   `electrical[].balancedImpedance|electrical[].impedanceRatio`, `electrical[].bands[].insertionLoss`,
   `electrical[].bands[].returnLoss|electrical[].bands[].vswr`, `electrical[].bands[].amplitudeBalance`,
   `electrical[].bands[].phaseBalance`, `electrical[].powerRatings`. Curves: none; S-parameters stay
   pointers (PEAS `sParameterReference`). The existing magnetics paths `electrical[].inductance` /
   `dcResistances` / `ratedCurrents` keep their subtype lists, which do not include `balun`.

## Open questions for the owner

1. Do LTCC / thin-film baluns, which have no magnetic core, belong in MAS? Recommended: yes, with
   `construction` saying so. Vendors list them together with wound baluns, the fields are identical, and
   moving them to a separate RF module would split one product category across two schemas.
2. Should `phaseBalance` be in degrees (as printed, recommended) or radians? This follows the PEAS RF-band
   proposal's choice on angles.
