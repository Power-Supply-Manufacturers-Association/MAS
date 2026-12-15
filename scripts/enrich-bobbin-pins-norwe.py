#!/usr/bin/env python3
"""Write the pin size, pin length and pin rail position of Norwe bobbins, from Norwe's drawings.

Companion of ``enrich-bobbin-pinouts-norwe.py`` (ABT #1198), which reads the footprint. This one
reads what is left to place a pin (ABT #3614), and nothing is carried from one part to another:

* ``pinDescription`` section: the part's own sheet names its solder pin by code ("z808/ua"), and
  Norwe's family catalogues list the code ("Survey of Solder-pins": z808 = 8 x 0.88 x 0.6 mm).
* ``pinDescription`` length: the toleranced length the sheet dimensions beyond the pin standoff
  ("5 +-0.3"), NOT the catalogue's L, which is the whole pin including the part inside the plastic.
* ``railDistance``: centre of the column to the pin standoff. The sheet prints it as a chain
  ("4.6", "7.8"), so the chain is walked from the pin's base to the column's centre line.

How a drawing is read (vector content only, no OCR)
---------------------------------------------------
1. SCALE. Every printed number is paired with the extension lines it can span. The scale is the one
   most numbers of the sheet agree on; at least 5 numbers and 60 % of them must fit it.
2. CENTRE LINE. Sizes symmetric about the column (its bore, its tube, the winding length, the
   flange-to-flange height, the circles of a round column) share one midline. The centre is the
   midline that at least two different printed sizes share, one of them matching the record's own
   bore (horizontal) or winding length (vertical). One size alone is accepted only when it equals
   the record's value and no other size in the view does.
3. CHAIN. The printed numbers are walked from the pin's base to an edge of a size centred on that
   midline. The sum must agree with the drawing within 0.2 mm.
4. MEASURED. Where the sheet prints no complete chain, the distance is measured at the sheet's
   scale and the report says ``measured`` (Alf's decision, 2026-12-13). On the sheets that do print
   the chain, measured and printed agree within 0.06 mm (p95), 0.16 mm at worst.

Pin COUNT is not read here, and must never be read off the type code. The digit after the dash in
Norwe's type code ("EE 12.6/1k/7-8/7.5", "PQ 20-16/1k/-6/ii") follows the solder pin (z808/z809 ->
"-8", z606..z609 -> "-6"); it is not a count. The catalogue import of 2026-04-11 took it for one and
gave 43 records the wrong numberPins and name (ABT #3614, corrected from the pin-side grids). The
count comes from the drawing's grid, as in enrich-bobbin-pinouts-norwe.py, which refuses a record
whose count the drawing contradicts.

Refused, one report row each: solder tags (no pins), two pin options the sheet does not tell apart
("without Potting Box" does tell them apart), a centre that is not proven, a pin code the catalogues
do not list, a record whose orientation the drawing contradicts.

Usage:
    scripts/enrich-bobbin-pins-norwe.py --sheets DIR --catalogues DIR --report CSV [--write]

DIR holds the sheets (``10220a01.pdf``) and the family catalogues (``13201a01.pdf`` ..
``13217a01.pdf``), both from https://www.norwe.eu/documents ("Technical Drawings" and "Product
Families"). Without --write the records are left alone and only the report is made.
"""
from __future__ import annotations

import argparse
import collections
import csv
import heapq
import importlib.util
import json
import re
import statistics
import subprocess
from pathlib import Path

import pdfplumber

ROOT = Path(__file__).resolve().parent.parent
DATA = ROOT / "data" / "bobbins.ndjson"
_spec = importlib.util.spec_from_file_location(
    "norwe_pinouts", Path(__file__).with_name("enrich-bobbin-pinouts-norwe.py"))
norwe = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(norwe)

# Record labels that state a size centred on the column: across it, and along it.
BORE = {"e": ["f"], "er": ["f"], "etd": ["d1", "d2", "d3"], "ec": ["D3", "D2", "D1"],
        "efd": ["f3", "f1"], "ep": ["d1", "d2", "d3"]}
LENGTH = {"e": ["l2"], "er": ["l2"], "etd": ["h1", "h2"], "rm": ["H2"], "pq": ["H1", "H2"],
          "ep": ["h"]}
FOOTER = 690                      # pt; the address block starts below
CHAIN_AGREES = 0.2                # mm, printed chain against the drawing
VIEWS_AGREE = 0.3                 # mm, two views of one sheet

Size = collections.namedtuple("Size", "top bottom mm kind")


def pin_catalogue(folder: Path) -> dict:
    """code -> ("rectangular", x, y, whole length) or ("round", d, d, whole length), in mm."""
    pins, forms = {}, {}

    def add(code, pin, source):
        if pins.setdefault(code, pin) != pin:
            raise ValueError(f"{source.name}: pin {code} is {pin}, another catalogue says {pins[code]}")

    for pdf in sorted(folder.glob("132*.pdf")):
        text = subprocess.run(["pdftotext", "-layout", str(pdf), "-"], check=True,
                              capture_output=True, text=True).stdout
        # "z808/ua  73294-212  8  0.88  0.6"  and  "f810/ua  77910-212  10  0.8"
        for m in re.finditer(r"\b([zhfux]\d{3})/ua\s+\d{5}-\d{3}[ ]+(\d+(?:\.\d+)?)[ ]+(\d+\.\d+)"
                             r"(?:[ ]{1,12}(\d+\.\d+))?(?![ ]*/)", text):
            code, length, x, y = m[1], float(m[2]), float(m[3]), m[4]
            if code[0] in "zh":
                if y:
                    add(code, ("rectangular", x, float(y), length), pdf)
            else:
                add(code, ("round", x, x, length), pdf)
        # The other layout: "z8  0.88 / 0.035  0.60 / 0.024" for the form, "z813/ua 73299-212
        # 13.0 / 0.512" for the length.
        for m in re.finditer(r"\b(z\d)\s+(\d\.\d+) / \d\.\d+\s+(\d\.\d+) / \d\.\d+", text):
            forms[m[1]] = (float(m[2]), float(m[3]))
        for m in re.finditer(r"\b(z\d{3})/ua\s+\d{5}-\d{3}\s+(\d+\.\d+) / \d\.\d+", text):
            if m[1][:2] in forms:
                add(m[1], ("rectangular", *forms[m[1][:2]], float(m[2])), pdf)
    if not pins:
        raise ValueError(f"no solder-pin table found in {folder}/132*.pdf")
    return pins


def _tolerance(mm, scale):
    return max(0.2, min(0.15 * scale, 0.03 * scale * mm), 0.008 * scale * mm)


def _circle(points):
    """(x, y, radius) of the circle through a curve's points, or None when it is not an arc."""
    if len(points) < 3:
        return None
    (ax, ay), (bx, by), (cx, cy) = points[0], points[len(points) // 2], points[-1]
    if abs(ax - cx) + abs(ay - cy) < 0.05:
        cx, cy = points[max(1, len(points) // 4)]
    d = 2 * (ax * (by - cy) + bx * (cy - ay) + cx * (ay - by))
    if abs(d) < 1e-3:
        return None
    a2, b2, c2 = ax * ax + ay * ay, bx * bx + by * by, cx * cx + cy * cy
    x = (a2 * (by - cy) + b2 * (cy - ay) + c2 * (ay - by)) / d
    y = (a2 * (cx - bx) + b2 * (ax - cx) + c2 * (bx - ax)) / d
    r = ((ax - x) ** 2 + (ay - y) ** 2) ** 0.5
    if max(abs(((px - x) ** 2 + (py - y) ** 2) ** 0.5 - r) for px, py in points) > 0.15:
        return None
    return x, y, r


def read_sheet(path: Path) -> dict | None:
    """Scale, vertical sizes (dimensions and circles) and toleranced pin lengths of a sheet.

    None when the sheet has no readable type table above its drawing."""
    page = pdfplumber.open(str(path)).pages[0]
    text = page.extract_text() or ""
    tokens = norwe._tokens(page)
    heads = [t["bottom"] for t in tokens
             if re.search(r"Solder-(pin|tag)|Coilformer", t["t"]) and t["top"] < 480 and t["x0"] < 200]
    if not heads:
        return None                # several sheets printed over each other (90077a01.pdf)
    top = max(heads)
    panel = [t for t in tokens if t["t"] == "Grid" and t["x0"] > 250]
    right = panel[0]["x0"] - 25 if panel else 420

    vertical, horizontal = [], []
    for o in page.lines:
        if not top <= o["top"] <= FOOTER:
            continue
        if abs(o["x0"] - o["x1"]) < 0.1 and o["bottom"] - o["top"] > 0.8:
            vertical.append((o["x0"], o["top"], o["bottom"]))
        if abs(o["top"] - o["bottom"]) < 0.1 and o["x1"] - o["x0"] > 0.8:
            horizontal.append((o["top"], o["x0"], o["x1"]))

    # "z606 A=3.5+-0.3": the length is a letter in the drawing and a legend beside it.
    legend = {m[1]: float(m[2]) for m in
              re.finditer(r"\b([zh]\d{3})\s+[A-Z]\s*=\s*(\d+(?:\.\d+)?)\s*±", text)}
    bare = re.search(r"\b([zh]\d{3})\s+[A-Z]\s*=[^\n]*\n[^\n]*without Potting Box", text)

    labels = []
    for t in tokens:
        if not top <= t["top"] <= FOOTER or (t["up"] and t["x0"] > right):
            continue
        # millimetres are printed larger than the inches under them
        if (t["size"] if t["up"] else t["x1"] - t["x0"]) < 6:
            continue
        s = t["t"].replace("Ø", "").strip("□ ")
        number = re.match(r"^(\d+(?:\.\d+)?)", s)
        letter = not t["up"] and bool(legend) and s != "M" and re.fullmatch("[A-Z]", s)
        if not number and not letter:
            continue
        if t["up"]:
            beside = [o for o in tokens if o["up"] and abs(o["top"] - t["top"]) < 4]
            toleranced = "±" in t["t"] or any("±" in o["t"] and -1 < o["x0"] - t["x1"] < 3 for o in beside)
            diameter = "Ø" in t["t"] or any("Ø" in o["t"] and -1 < t["x0"] - o["x1"] < 4 for o in beside)
            at, centre, edges, lines = t["bottom"], (t["x0"] + t["x1"]) / 2, vertical, horizontal
        else:
            toleranced = "±" in t["t"] or any(
                "±" in o["t"] and not o["up"] and abs(o["x0"] - t["x0"]) < 3
                and -2 < t["top"] - o["bottom"] < 3 for o in tokens)
            diameter = "Ø" in t["t"]
            at, centre, edges, lines = t["x1"], (t["top"] + t["bottom"]) / 2, horizontal, vertical
        spans = {}
        for line in {round(o[0], 1) for o in lines if at - 1.5 <= o[0] <= at + 5}:
            levels = sorted({round(e[0], 2) for e in edges if e[1] - 1 <= line <= e[2] + 1})
            for i, a in enumerate(levels):
                for b in levels[i + 1:]:
                    if a - 45 < centre < b + 45 and b - a > 1:
                        spans[(a, b)] = abs((a + b) / 2 - centre)
        labels.append({"mm": float(number[1]) if number else None, "upright": t["up"], "spans": spans,
                       "pin": toleranced or bool(letter), "diameter": diameter})

    voters = [l for l in labels if l["mm"] and l["mm"] >= 2]
    scale, fits = None, 0
    for k in sorted({round((b - a) / l["mm"], 3) for l in voters if l["mm"] >= 4 for a, b in l["spans"]}):
        if 0.6 < k < 6:
            n = sum(any(abs(b - a - k * l["mm"]) <= max(0.15, 0.005 * k * l["mm"]) for a, b in l["spans"])
                    for l in voters)
            if n > fits:
                scale, fits = k, n
    sheet = {"text": text, "legend": legend, "bare": bare and bare[1], "scale": scale, "fits": fits,
             "voters": len(voters), "sizes": [], "pins": [], "rulings": sorted(h[0] for h in horizontal),
             "diameters": {l["mm"] for l in labels if l["mm"] and l["mm"] >= 3 and l["diameter"]}}
    if not scale:
        return sheet

    for l in labels:
        if l["upright"]:
            continue
        for mm in [l["mm"]] if l["mm"] else sorted(set(legend.values())):
            spans = sorted((d, a, b) for (a, b), d in l["spans"].items()
                           if abs(b - a - scale * mm) <= _tolerance(mm, scale))
            if spans:
                sheet["pins" if l["pin"] else "sizes"].append(Size(spans[0][1], spans[0][2], mm, "dimension"))
    circles = []
    for c in page.curves:
        if not top <= c["top"] <= FOOTER or c["x0"] > right:
            continue
        w, h = c["x1"] - c["x0"], c["bottom"] - c["top"]
        if abs(w - h) <= 0.25 and w >= 4:
            circles.append(((c["x0"] + c["x1"]) / 2, (c["top"] + c["bottom"]) / 2, w / 2))
        arc = _circle([(float(x), float(y)) for x, y in c.get("pts", [])])
        if arc and arc[2] > 2:
            circles.append(arc)
    for mm in {l["mm"] for l in labels if l["mm"] and l["mm"] >= 3}:
        for x, y, r in circles:
            if abs(2 * r - scale * mm) <= _tolerance(mm, scale):
                sheet["sizes"].append(Size(y - r, y + r, mm, "circle"))
    return sheet


def _bounds(dimension):
    """Every value a record's dimension states, in mm."""
    if isinstance(dimension, (int, float)):
        return [dimension * 1e3]
    return [dimension[k] * 1e3 for k in ("minimum", "nominal", "maximum") if k in dimension]


def _view_end(sheet, pin):
    """The side view ends at the first 14 pt gap below the pin; the plan view is under it."""
    end = pin.bottom
    for y in sheet["rulings"]:
        if y > end:
            if y - end > 14:
                break
            end = y
    return end


def rail_distance(sheet: dict, functional: dict):
    """({"mm", "how", "pin", "centre"}, None), or (None, reason)."""
    scale = sheet["scale"]
    if not scale or sheet["fits"] < 5 or sheet["fits"] < 0.6 * sheet["voters"]:
        return None, f"no scale: {sheet['fits']} of {sheet['voters']} printed numbers agree on one"
    pins = [p for p in sheet["pins"] if 2 <= p.mm <= 15]
    if not pins:
        return None, "no toleranced pin length dimensioned along the pin"
    vertical = functional["orientation"] == "vertical"
    dimensions = functional["dimensions"]
    stated = [_bounds(dimensions[label]) for label in
              (LENGTH if vertical else BORE).get(functional["family"], []) if label in dimensions]
    pitch = functional["pinout"].get("pitch", [])
    pitches = {round(p * 1e3, 2) for p in (pitch if isinstance(pitch, list) else [pitch])}
    tol = max(0.2, min(0.12 * scale, 0.3))

    found, ties = [], False
    for pin in pins:
        midlines = []
        end = _view_end(sheet, pin)
        for size in sheet["sizes"]:
            middle = (size.top + size.bottom) / 2
            if (size.mm < 1.2 or round(size.mm, 2) in pitches or pin.top - 0.3 < middle < pin.bottom + 0.3
                    or min(abs(middle - pin.top), abs(middle - pin.bottom)) / scale > 45 or middle > end):
                continue
            line = next((m for m in midlines if abs(m["at"] - middle) <= 0.3), None)
            if line is None:
                line = {"at": middle, "sizes": []}
                midlines.append(line)
            if not any(abs(s.mm - size.mm) < 0.15 for s in line["sizes"]):
                line["sizes"].append(size)
        proven = [m for m in midlines if len(m["sizes"]) >= 2 and any(
            min(b) - 0.2 <= s.mm <= max(b) + 0.2 for s in m["sizes"] for b in stated)]
        if not proven:
            exact = [m for m in midlines if any(
                abs(s.mm - v) <= 0.051 for s in m["sizes"] for b in stated for v in b)]
            proven = exact if len(exact) == 1 else []
        if not proven:
            continue
        if vertical and any(s.kind == "circle" for m in proven for s in m["sizes"]):
            return None, "the record says vertical, the drawing shows the column lying"
        best = max(len(m["sizes"]) for m in proven)
        proven = [m for m in proven if len(m["sizes"]) == best]
        if len(proven) > 1:
            ties = True
            continue
        sizes = proven[0]["sizes"]
        centre = statistics.mean((s.top + s.bottom) / 2 for s in sizes)
        base = min((pin.top, pin.bottom), key=lambda y: abs(y - centre))
        measured = abs(base - centre) / scale

        # level -> what is left from that level to the centre line
        to_centre = [(s.top, s.mm / 2) for s in sizes] + [(s.bottom, -s.mm / 2) for s in sizes]
        if any(s.kind == "circle" for s in sizes):
            for d in sheet["diameters"]:
                to_centre += [(centre - d * scale / 2, d / 2), (centre + d * scale / 2, -d / 2)]
        queue, seen, printed = [(0, 0.0, base)], [], None
        while queue and printed is None:
            steps, walked, level = heapq.heappop(queue)
            if steps > 5 or any(abs(level - y) < 0.12 for y in seen):
                continue
            seen.append(level)
            for y, rest in to_centre:
                if abs(level - y) <= tol and abs(abs(walked + rest) - measured) <= CHAIN_AGREES:
                    printed = (steps, abs(walked + rest))
                    break
            for s in sheet["sizes"]:
                if abs(s.top - level) <= tol:
                    heapq.heappush(queue, (steps + 1, walked + s.mm, s.bottom))
                if abs(s.bottom - level) <= tol:
                    heapq.heappush(queue, (steps + 1, walked - s.mm, s.top))
        found.append({"printed": printed, "measured": measured, "pin": pin.mm,
                      "centre": sorted(s.mm for s in sizes)})
    if not found:
        return None, "two possible centre lines" if ties else "the column's centre line is not proven"
    if max(f["measured"] for f in found) - min(f["measured"] for f in found) > VIEWS_AGREE:
        return None, "two views give different rail positions"
    chains = sorted((f for f in found if f["printed"]), key=lambda f: f["printed"])
    if chains:
        f = chains[0]
        return {"mm": round(f["printed"][1], 3), "how": "printed", **f}, None
    f = found[0]
    if len(f["centre"]) < 2:
        return None, "no printed chain, and one size alone does not prove the centre for a measurement"
    return {"mm": round(f["measured"], 2), "how": "measured", **f}, None


def pin_option(sheet: dict, catalogue: dict):
    """(code, protruding length or None when the drawing states it as a number), or (None, reason)."""
    codes = sorted(set(re.findall(r"Solder-pin:\s*([a-z]\d{3})/", sheet["text"])))
    if not codes:
        tags = "Solder-tag" in sheet["text"]
        return None, "solder tags, no pins" if tags else "the sheet names no solder pin"
    if len(codes) == 1:
        code = codes[0]
    elif sheet["bare"] in codes:
        code = sheet["bare"]
    else:
        return None, f"two pin options the sheet does not tell apart: {', '.join(codes)}"
    if code not in catalogue:
        return None, f"pin {code} is in none of the catalogues"
    return (code, sheet["legend"].get(code)), None


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--sheets", type=Path, required=True)
    parser.add_argument("--catalogues", type=Path, required=True)
    parser.add_argument("--report", type=Path, required=True)
    parser.add_argument("--write", action="store_true")
    args = parser.parse_args()

    catalogue = pin_catalogue(args.catalogues)
    lines = DATA.read_text(encoding="utf-8").splitlines()
    sheets, rows, counts = {}, [], collections.Counter()
    for i, line in enumerate(lines):
        record = json.loads(line)
        functional = record["functionalDescription"]
        pinout = functional.get("pinout")
        if record.get("manufacturerInfo", {}).get("name") != "Norwe" or not pinout:
            continue
        file = record["manufacturerInfo"]["datasheetUrl"].rsplit("/", 1)[-1].lower()
        row = {"name": record["name"], "reference": record["manufacturerInfo"]["reference"], "sheet": file}
        rows.append(row)

        def refuse(reason):
            row.update(status="refused", reason=reason)
            counts[re.sub(r":.*", "", reason)] += 1

        if file not in sheets:
            sheets[file] = read_sheet(args.sheets / file)
        sheet = sheets[file]
        if sheet is None:
            refuse("the sheet has no readable type table")
            continue
        option, reason = pin_option(sheet, catalogue)
        if not option:
            refuse(reason)
            continue
        code, stated_length = option
        row["pin"] = code
        rail, reason = rail_distance(sheet, functional)
        if not rail:
            refuse(reason)
            continue
        length = stated_length if stated_length is not None else rail["pin"]
        shape, x, y, whole = catalogue[code]
        if length >= whole:
            refuse(f"the sheet's pin length {length} mm is not shorter than the whole pin, {whole} mm")
            continue
        if "pinDescription" in pinout or "railDistance" in pinout:
            refuse("the record already states a pin or a rail")
            continue
        pinout["pinDescription"] = {"shape": shape, "type": "tht",
                                    "dimensions": [round(v * 1e-3, 8) for v in (x, y, length)]}
        pinout["railDistance"] = round(rail["mm"] * 1e-3, 8)
        row.update(status="written", reason="", x_mm=x, y_mm=y, length_mm=length, rail_mm=rail["mm"],
                   rail_how=rail["how"], rail_measured_mm=round(rail["measured"], 3),
                   centre_mm=" ".join(map(str, rail["centre"])),
                   footprint="yes" if "pitch" in pinout and "rowDistance" in pinout else "no")
        counts["written, rail " + rail["how"]] += 1
        lines[i] = json.dumps(record, ensure_ascii=False)

    with args.report.open("w", newline="", encoding="utf-8") as f:
        writer = csv.DictWriter(f, ["name", "reference", "sheet", "pin", "status", "reason", "x_mm", "y_mm",
                                    "length_mm", "rail_mm", "rail_how", "rail_measured_mm", "centre_mm",
                                    "footprint"])
        writer.writeheader()
        writer.writerows(rows)
    if args.write:
        DATA.write_text("\n".join(lines) + "\n", encoding="utf-8")
    for reason, n in counts.most_common():
        print(f"{n:4}  {reason}")


if __name__ == "__main__":
    main()
