# MAS-RFC 0026 — Inductor equivalent-circuit model variant in `magneticDatasheetInfo.model`

- **Status:** Implemented in MAS 3.2.0. Alf approved drafting on 2026-12-24 and landing on 2026-12-25; open questions 1–3 below were taken at their recommended answers (`inductor`, all four elements required, ETQPAMR68JFW held).
- **Type:** Additive (non-breaking) schema change. The generated C++ binding renames one class (see *Compatibility*).
- **Author:** drafted 2026-12-24
- **Created:** 2026-12-24
- **Depends on:** nothing. No PEAS change and no new cross-module `$ref`.
- **Patch:** drafted against MAS `origin/main` 8ea9d54 and landed unchanged on it.
- **Example record:** [`0026-inductor-equivalent-circuit-model.example.json`](0026-inductor-equivalent-circuit-model.example.json) (Panasonic ETQP3M100KVN).

## Summary

`magneticDatasheetInfo.model` is a closed `oneOf` with one variant, `chipBead`. Its description already
expects that "transformer / inductor variants can be added to this oneOf". Panasonic publishes an
equivalent-circuit model for its ETQP power inductors: **R2 in series with (L1 ‖ R1 ‖ C1)**. That is the
chip-bead topology (rs, then rp ‖ cp ‖ lp). These values cannot be stored today. Writing them as
`subtype: "chipBead"` would claim the part is a bead, and a Kelvin substitution gate or a MasConverter
lowering that branches on the subtype would treat it as one.

This RFC adds a second closed variant, `subtype: "inductor"`, with the same four element names.

## Evidence

154 Panasonic "Equivalent circuit models" sheets were pulled from the manufacturer's own site
(`industrial.panasonic.com/content/data/CC/files/<part>.zip`, staged in
`TAS/staging/vendor_pull/panasonic_1222`). The values were extracted to
`TAS/staging/vendor_pull/w26_pan_etqp/model_values.tsv`: 158 rows, 154 part numbers, 4 duplicate rows that
agree. A column-aware second read matched all 632 values. The ×1.373 control was rejected 632/632.

Each sheet draws the circuit and prints one row:

```
Equivalent circuit models — Power Choke Coils for Automotive application
   Type       Part Number          L1       C1     R2        R1
6mm square   ETQP3M100KVN        9.81399u 10.33p 0.0749   16763.70
```

Of the 154 part numbers, 147 match live catalogue records, one each. With the model added, all 147 validate
against the patched `magnetic.json`. Sanity checks against the live datasheet values:
- L1 / nominal L lies within 0.8–1.2 for every matched part. For ETQP3M100KVN it is 9.81 µH vs 10 µH.
- R2 / DCR maximum lies within 0.75–1.02 for every matched part with a DCR maximum, except ETQPAMR68JFW
  (below). For ETQP3M100KVN it is 0.0749 Ω vs 0.0781 Ω. R2 is close to the typical DC resistance and is
  not interchangeable with the rating.
- Implied self-resonance 1/(2π√(L1·C1)) ranges from 3.3 MHz to 186 MHz, median 19 MHz.

Rows to **hold**: do not ingest these without a decision.
- **ETQPAMR68JFW**: the sheet itself prints R2 = 1312.85 and R1 = 0.000643 under the "R2 R1" header.
  These are swapped relative to every other sheet and to the part's 0.77 mΩ DCR maximum. Swapping them
  back would be our interpretation, not the sheet's.
- **ETQP4M220HFN** (in file `ETQP3M220HFN.pdf`), **ETQP3M1R2KFM** (in `ETQP4M1R2KFM.pdf`) and
  **ETQP5M2R5YSC** (in `ETQP6M2R5YSC___.pdf`): the part number printed inside the sheet differs from the
  file name, and none of these three printed part numbers is live. ETQP5M2R5YSC also has an unusually low
  R1 of 4.59 Ω.
- The other 4 not-live part numbers have no live row to attach to.

## Why a new variant, not reuse of `chipBead`

- `model` is keyed on `subtype` like `electrical[]`, and consumers branch on that discriminator.
  Labelling an inductor's model `chipBead` would be a false statement about the part.
- Generalising `chipBead` (renaming its const, or turning it into an untyped "series R + parallel RLC")
  would break every existing document and binding. That is a MAJOR change for no gain.
- The element names are kept identical (`rs`, `lp`, `rp`, `cp`), so a netlist emitter handles both
  variants with one code path.

## Change

### 1. `schemas/magnetic.json`: add a branch to `magneticDatasheetInfo.properties.model.oneOf`

```json
{ "$ref": "#/$defs/magneticDatasheetInductorModel" }
```

The `model` description is updated to name both variants.

### 2. `schemas/magnetic.json`: new `$defs` entry

```json
"magneticDatasheetInductorModel": {
    "title": "MagneticDatasheetInductorModel",
    "description": "Equivalent-circuit model of an inductor as its manufacturer publishes it (MAS-RFC 0026): a series resistance rs in series with the parallel combination of an inductance lp, a resistance rp and a capacitance cp, i.e. Z(jw) = rs + 1 / (1/rp + 1/(jw lp) + jw cp). The topology is the chip-bead model's; the element names are the same so one netlist emitter serves both. All four elements are the published values of this part, never fitted or derived by the data pipeline; a sheet printing another topology (a ladder, a skin-effect branch) does not fit this variant. Values are the model's, not the datasheet ratings: lp is not the nominal inductance and rs is not the DC-resistance maximum.",
    "type": "object",
    "properties": {
        "subtype": { "description": "Discriminator selecting this model variant.", "const": "inductor" },
        "rs": { "description": "Series resistance R_s, in Ohms (the element in series with the parallel tank; Panasonic prints it as R2).", "type": "number", "exclusiveMinimum": 0 },
        "lp": { "description": "Inductance L_p of the parallel tank, in Henries (Panasonic L1).", "type": "number", "exclusiveMinimum": 0 },
        "rp": { "description": "Parallel resistance R_p across L_p, in Ohms, modelling the losses that set the impedance peak at self-resonance (Panasonic R1).", "type": "number", "exclusiveMinimum": 0 },
        "cp": { "description": "Parallel (inter-winding) capacitance C_p across L_p, in Farads (Panasonic C1).", "type": "number", "exclusiveMinimum": 0 }
    },
    "required": ["subtype", "rs", "lp", "rp", "cp"],
    "additionalProperties": false
}
```

House style: the object is closed, the discriminator is pinned with `const`, values are SI, and there are
no defaults. All four elements are required because the model means nothing without any one of them. A
missing `rp` is not "infinite", and a missing `rs` is not "zero". `chipBead` is left exactly as it is: its
optional `rs` and unbounded numbers are not touched.

### 3. Dependency rule

The new definition is MAS-local and refs nothing outside `magnetic.json`. MAS keeps depending on PEAS only.

### 4. Docs, fixture, release bookkeeping (all in the patch)

- `docs/magnetic.md`: new section "Datasheet circuit model". Text below.
- `samples/magnetic/datasheet/model/panasonic_etqp3m100kvn_inductor.json`: a new fixture.
  `scripts/validate-fixtures.py` maps `magnetic/datasheet/model` to the `model` **union**
  (`magnetic.json#/$defs/magneticDatasheetInfo/properties/model`), so the `oneOf` discriminator is
  exercised rather than the branch alone.
- `CHANGELOG.md` *Added* entry; `VERSION` 3.1.0 → 3.2.0 (MINOR, additive); `proposals/README.md` index row.

## Docs text (`docs/magnetic.md`)

> **`inductor`.** The equivalent circuit that power-inductor makers print beside the datasheet (Panasonic
> "Equivalent circuit models" for ETQP: L1 ‖ R1 ‖ C1 in series with R2). `rs` is the series resistance (Ω),
> and `lp`, `rp`, `cp` are the inductance (H), resistance (Ω) and capacitance (F) of the parallel tank, so
> Z(jω) = rs + 1 / (1/rp + 1/(jω·lp) + jω·cp). The element names are those of the `chipBead` model, which has
> the same topology. All four are required and must be > 0. They are the maker's published model values,
> never fitted or derived by a data pipeline, and are not the datasheet ratings: `lp` is not the nominal
> inductance and `rs` is not the DC-resistance maximum (both sit in `electrical[]`). A model with another
> topology (a ladder, a skin-effect branch) does not fit this variant.

## Worked example: Panasonic ETQP3M100KVN

This is the live TAS record with only `datasheetInfo.model` and one provenance entry added. The full record
is in the `.example.json` file. Excerpt:

```json
"datasheetInfo": {
  "electrical": [{"subtype": "inductor", "inductance": {"nominal": 1e-05}, "dcResistance": {"maximum": 0.0781}, "...": "..."}],
  "model": {"subtype": "inductor", "rs": 0.0749, "lp": 9.81399e-06, "rp": 16763.7, "cp": 1.033e-11},
  "provenance": [
    "...existing entries...",
    {"source": "manufacturerDatasheet", "sourceName": "Panasonic equivalent circuit model",
     "sourceUrl": "https://industrial.panasonic.com/content/data/CC/files/ETQP3M100KVN.zip",
     "retrievedDate": "2026-12-22", "fields": ["model"],
     "verification": "valuesReadFromSource", "verificationDate": "2026-12-23",
     "verificationMethod": "'Equivalent circuit models' sheet (ETQP3M100KVN.pdf in the zip): L1 9.81399 uH, C1 10.33 pF, R2 0.0749 Ohm, R1 16763.70 Ohm; circuit L1 || R1 || C1 in series with R2."}
  ]
}
```

## Validation (in a scratch copy of MAS `origin/main` 8ea9d54 with the real sibling repos)

| Check | Base | Patched |
|---|---|---|
| `scripts/validate-fixtures.py` | 37/37 valid | 38/38 valid |
| `scripts/validate-samples.py` | 8/8 valid | 8/8 valid |
| `scripts/check-schema-version.py --base HEAD~1` | — | OK: VERSION 3.1.0 → 3.2.0, 1 schema file changed |
| Revert check: new fixture against the original `magnetic.json` | — | FAILS (37/38), so the fixture measures the change |
| Example record against `magnetic.json` | — | valid |
| 147 live ETQP records + their model against `magnetic.json` | — | 147/147 valid |
| Ad-hoc cases against the `model` union | — | 19/19 as expected: chipBead with or without `rs` still valid; inductor with all four valid; each of `rs`/`lp`/`rp`/`cp` missing, = 0 or < 0 rejected; extra key, unknown subtype, missing subtype, string value rejected |

`scripts/validate-db.py` was not run: the scratch copy has no LFS data. No live MAS or TAS record has a
`model` today (0 in `TAS/data/magnetics.ndjson`), so an additive `oneOf` branch cannot invalidate any.

## Compatibility

- **Documents:** additive. Every document valid today stays valid.
- **Generated C++ binding (quicktype):** checked by generating `magnetic.json` before and after the patch.
  quicktype merges the two object variants into one class. **`MagneticDatasheetChipBeadModel` is renamed
  `MagneticDatasheetModel`**, `ModelSubtype` gains `INDUCTOR`, and `get_model()` returns the new class.
  This is a source-level rename for any C++ code that names the class. A grep of MKF, PyOpenMagnetics,
  Kirchhoff, MAS `src/` and TAS `validator/` found no such code. MAS `src/MasConverter` has its own,
  unrelated `ChipBeadModel` struct. WebFrontend has the name only inside prebuilt `.wasm` binaries.
- Side finding, not caused by this RFC: the quicktype command in `BUILD.md` fails on `origin/main` as
  written. It names `./schemas/inputs/operatingPointExcitation.json`, which no longer exists (the MAS
  mirror was retired to PEAS), and `outputs.json#/properties/insulationCoordination` does not resolve
  under it. The comparison above used `magnetic.json` with its dependencies only.

## Consumers to update after acceptance (list only)

- **TAS data:** a set manifest adding `datasheetInfo.model` to the 147 matched live ETQP records from
  `w26_pan_etqp/model_values.tsv`, with the provenance entry shown above. The 4 held rows stay out.
- **MAS `src/MasConverter` (DATASHEET lowering, `mas_to_cias`):** today an `inductor` entry lowers to
  L = `inductance` plus R = `dcResistance` (resolved). When `model.subtype == "inductor"` is present, the
  published rs + lp ‖ rp ‖ cp network could be emitted instead, giving self-resonance and the ESR rise. That
  is a fidelity decision for Alf, with its own enum-reported origin. It is not part of this RFC.
- **TAS Blade Runner (`validator/src/magnetics*.cpp`):** possible checks are `MAG_MODEL_L_VS_NOMINAL`
  (lp outside the record's inductance tolerance band, or 0.8–1.2 × nominal, SUSPICIOUS),
  `MAG_MODEL_RS_ABOVE_DCR_MAX` (rs > dcResistance maximum, SUSPICIOUS: it would have caught ETQPAMR68JFW),
  and `MAG_MODEL_SRF_VS_STATED` (1/(2π√(lp·cp)) against a stated `selfResonantFrequency`).
- **TAS metrics (`scripts/metrics_spec.json`):** no expected-field rule. Most makers publish no model, so
  expecting one would dilute QUALITY. Optionally count it as a bonus field.
- **Kelvin / MKF / PyOpenMagnetics:** no reader today, so no change is required.

## Open questions for Alf

1. **Subtype name `inductor` (recommended, matching `electrical[].subtype`)**, or a topology name such as
   `seriesRParallelRlc` that could also cover future CMC or transformer leakage models?
2. **All four elements required (recommended)**, or `rp` optional for makers that print only Rs + (L ‖ C)?
   An optional `rp` would need a stated meaning, and "absent = not printed" is not "infinite".
3. **ETQPAMR68JFW:** hold it (recommended), or store it with R1 and R2 swapped back, with a
   verificationMethod saying the sheet prints them swapped?
