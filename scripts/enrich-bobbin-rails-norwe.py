#!/usr/bin/env python3
"""Write `pinout.railBlocks` (the pin rail as drawn) of Norwe bobbins, measured on Norwe's drawings.

Companion of ``enrich-bobbin-pins-norwe.py`` (ABT #3614); this is ABT #3622. ``norwe-rail-recipes.json``
beside this file says, per sheet, WHICH blocks the rail is made of and roughly where; every number that
reaches the catalogue is then measured here on the sheet's vector lines. A face with no line to sit on
is an error, never a guess.

The frame of a recipe, in mm, whatever the orientation:
    x  along the pin rows            (record x)
    r  across the rows               (record z on a vertical former, y on a horizontal one)
    d  from the column centre towards the pins   (record -y on a vertical former, -z on a horizontal one)
Norwe draws the pins upwards: view A, top left, shows r to the right and d up; view B, top right, x to
the right and d up; view C, the plan, bottom left, r to the right and x down.

How a face is measured
----------------------
1. SCALE: the median of the printed sizes of 8 mm and more over the lines they span (at least two must
   agree within 1 %).
2. ORIGINS: per view. The two upper views can be shifted against each other along d (0.75 mm on
   90575a01), so each gets its own centre: the midline shared by line pairs a printed size apart, one of
   which is a size the record states. The pins must then be drawn where the record puts them.
3. SNAP: the nearest object line (not a thin extension line) within 0.3 mm of the recipe's face that runs
   along the block, in every view that shows the face. Views that disagree by more than 0.2 mm are an
   error until the recipe says which view counts and why.
4. PRINTED WINS: if the sheet prints the position (a size symmetric about the centre, or a chain of
   printed sizes from one) and it agrees with the measured one within 0.2 mm, the printed value is taken;
   otherwise the measured value is kept and the disagreement is reported.

A recipe (key = sheet without .pdf):
    "blocks": [{"at": "perPin|perRow|perEnd|perCorner|single", "x": [lo, hi], "r": [lo, hi], "d": [lo, hi],
                "view": {"x0": ["B", "why"]},      optional: the view that counts for that face
                "joint": {"r0": ["1.r1", "why"]},  optional: no line because the face lies on face r1 of
                                                   block 1 (0-based), which is drawn
                "corner": {"r0": "why"},           optional: no line along the face, but a drawn line that lies
                                                   on another face of the block ends there (a slope begins)
                "notch": {"d1": "why"},            optional: the face shows only as the bottoms of rounded notches,
                                                   short lines that need not run along the block
                "approx": "what the box simplifies"}]
    "same": "90571a01"             another sheet with the identical line work, whose blocks are used
    "origin": {"R0": pt, ...}      optional, page position of an origin the labels do not give
    "refuse": {"*": "reason"}      or per reference
    "note": "..."                  goes to the report
Faces are named x0 x1 r0 r1 d0 d1. perPin x is from the pin, perRow / perCorner r is the positive row,
perEnd / perCorner x the positive end.

Checks on every bobbin before it is written: schema; no cut into the core at its maximum outside sizes;
nothing in the winding window; every pin meets a block; every block is joined to the former's flange or
tube. ``--counter-check`` moves each rail by 3 mm and requires the checks to reject it.

Usage:
    scripts/enrich-bobbin-rails-norwe.py --sheets DIR --peas PEAS/schemas --report CSV
        [--only 90575a01,...] [--overlays DIR] [--counter-check] [--write]
"""
from __future__ import annotations

import argparse
import collections
import csv
import importlib.util
import io
import itertools
import json
import math
import re
import statistics
import subprocess
from pathlib import Path

import pdfplumber

ROOT = Path(__file__).resolve().parent.parent
DATA = ROOT / "data" / "bobbins.ndjson"
RECIPES = Path(__file__).with_name("norwe-rail-recipes.json")
_spec = importlib.util.spec_from_file_location(
    "norwe_pinouts", Path(__file__).with_name("enrich-bobbin-pinouts-norwe.py"))
norwe = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(norwe)

SNAP = 0.3                # mm, recipe to line
PRINTED = 0.2             # mm, printed against measured
SAME_LINE = 0.08          # mm, faces of two blocks on one line
VIEWS = 0.2               # mm, one face in two views
THIN = 0.32               # pt, extension and dimension lines are thinner
FOOTER = 690              # pt
WINDOW_TOLERANCE = 0.2    # mm, the record's window is a limit size, the drawing is nominal
JOINED = 0.2              # mm, idem for the flange a rail block sits on
BORE = {"e": "cf", "er": "cf", "etd": ["d3"], "ep": ["d3"], "ec": ["D3"]}     # labels of the column opening
TOP_VIEWS = ("A", "B")


class Refused(Exception):
    """The bobbin cannot be filled, and why."""


# ---------------------------------------------------------------- reading a sheet

def _merge(segments, gap):
    """[(level, start, end)] with collinear pieces (dashes) joined."""
    groups, out = [], []
    for s in sorted(segments):
        if groups and s[0] - groups[-1][0][0] < 0.12:
            groups[-1].append(s)
        else:
            groups.append([s])
    for group in groups:
        level, first = statistics.mean(s[0] for s in group), len(out)
        for _, a, b in sorted(group, key=lambda s: s[1]):
            if len(out) > first and a - out[-1][2] <= gap:
                out[-1][2] = max(out[-1][2], b)
            else:
                out.append([level, a, b])
    return out


def _flatten(path):
    """The curve's points, with its Beziers sampled."""
    points, here, start = [], None, None
    for command, *p in path:
        if command == "c":
            for i in range(1, 13):
                t = i / 12
                w = ((1 - t) ** 3, 3 * t * (1 - t) ** 2, 3 * t * t * (1 - t), t ** 3)
                q = (here, *p)
                points.append((sum(a * b[0] for a, b in zip(w, q)), sum(a * b[1] for a, b in zip(w, q))))
        elif command in "ml":
            points.append(p[0])
        elif command == "h":
            points.append(start)
        else:
            raise ValueError(f"path command {command}")
        if p:
            here = p[-1]
        if command == "m":
            start = here
    return points


def read_sheet(pdf: Path) -> dict:
    page = pdfplumber.open(str(pdf)).pages[0]
    tokens = norwe._tokens(page)
    heads = [t["bottom"] for t in tokens if re.search(r"Solder-(pin|tag)|Coilformer|Self-tap", t["t"])
             and t["top"] < 480 and t["x0"] < 200]
    if not heads:
        raise Refused("the sheet has no readable type table")
    top = max(heads)
    grid = [t for t in tokens if t["t"] == "Grid" and t["x0"] > 250]
    right = grid[0]["x0"] - 5 if grid else 420
    inside = lambda o: top <= o["top"] <= FOOTER and o["x0"] <= right
    H, V, thin_h, thin_v, round_h, round_v, hidden_h, hidden_v = ([] for _ in range(8))
    for o in filter(inside, page.lines):
        thin = o["linewidth"] < THIN
        if abs(o["x0"] - o["x1"]) < 0.1:
            (thin_v if thin else V).append((o["x0"], o["top"], o["bottom"]))
        elif abs(o["top"] - o["bottom"]) < 0.1:
            (thin_h if thin else H).append((o["top"], o["x0"], o["x1"]))
    for c in filter(inside, page.curves):
        points = _flatten(c["path"])
        if c["linewidth"] < THIN:                           # a hidden edge drawn as one bent thin line
            for (x0, y0), (x1, y1) in zip(points, points[1:]):
                if abs(x0 - x1) < 0.05 and abs(y0 - y1) > 0.3:
                    hidden_v.append((x0, min(y0, y1), max(y0, y1)))
                elif abs(y0 - y1) < 0.05 and abs(x0 - x1) > 0.3:
                    hidden_h.append((y0, min(x0, x1), max(x0, x1)))
            continue
        for (x0, y0), (x1, y1) in zip(points, points[1:]):
            if abs(x0 - x1) < 0.05 and abs(y0 - y1) > 0.3:
                V.append((x0, min(y0, y1), max(y0, y1)))
            elif abs(y0 - y1) < 0.05 and abs(x0 - x1) > 0.3:
                H.append((y0, min(x0, x1), max(x0, x1)))
        for axis, out in ((0, round_v), (1, round_h)):     # where a round part ends
            for end in (min, max):
                level = end(p[axis] for p in points)
                near = [p[1 - axis] for p in points if abs(p[axis] - level) < 0.12]
                out.append((level, min(near) - 0.2, max(near) + 0.2))
    for r in filter(inside, page.rects):
        if THIN <= r["linewidth"] <= 0.6:
            H += [(r["top"], r["x0"], r["x1"]), (r["bottom"], r["x0"], r["x1"])]
            V += [(r["x0"], r["top"], r["bottom"]), (r["x1"], r["top"], r["bottom"])]
    edges = {True: thin_v + V, False: thin_h + H}
    lines = {True: thin_h, False: thin_v}
    labels = []
    for t in tokens:
        if not top <= t["top"] <= FOOTER or t["x0"] > right:
            continue
        if (t["size"] if t["up"] else t["x1"] - t["x0"]) < 6:
            continue
        m = re.match(r"^(\d+(?:[.,]\d+)?)", t["t"].replace("Ø", "").strip("□ "))
        if not m:
            continue
        up = t["up"]
        at = t["bottom"] if up else t["x1"]
        c = (t["x0"] + t["x1"]) / 2 if up else (t["top"] + t["bottom"]) / 2
        spans = {}
        for line in {round(o[0], 1) for o in lines[up] if at - 1.5 <= o[0] <= at + 5}:
            levels = sorted({round(e[0], 2) for e in edges[up] if e[1] - 1 <= line <= e[2] + 1})
            for a, b in itertools.combinations(levels, 2):
                if a - 45 < c < b + 45 and b - a > 1:
                    spans[a, b] = abs((a + b) / 2 - c)
        labels.append((float(m[1].replace(",", ".")), up, spans, (t["x0"] + t["x1"]) / 2))
    voters = [l[:3] for l in labels if l[0] >= 2]
    best = (0, None)
    for k in sorted({round((b - a) / mm, 3) for mm, _, spans in voters if mm >= 4 for a, b in spans}):
        if 0.6 < k < 6:
            n = sum(any(abs(b - a - k * mm) <= max(0.15, 0.005 * k * mm) for a, b in spans)
                    for mm, _, spans in voters)
            best = max(best, (n, k), key=lambda q: q[0])
    k = best[1]
    if k is None:
        raise Refused("no printed size fits the drawing: no scale")
    sizes = []                                              # (upright label, from, to, mm, label's x)
    for mm, up, spans, x in labels:
        ok = sorted((off, a, b) for (a, b), off in spans.items()
                    if abs(b - a - k * mm) <= max(0.25, min(0.15 * k, 0.03 * k * mm), 0.008 * k * mm))
        if ok:
            sizes.append((up, ok[0][1], ok[0][2], mm, x))
    big = [(b - a) / mm for _, a, b, mm, _ in sizes if mm >= 8]
    if len(big) < 2 or sum(abs(q / statistics.median(big) - 1) < 0.01 for q in big) < 2:
        raise Refused("fewer than two printed sizes of 8 mm or more agree on the scale")
    return dict(H=_merge(H, 1.3) + [list(o) for o in round_h], V=_merge(V, 1.3) + [list(o) for o in round_v],
                hidden_h=hidden_h, hidden_v=hidden_v, thin_v=thin_v, sizes=sizes, scale=statistics.median(big), agree=(best[0], len(voters)))


# ---------------------------------------------------------------- the record

def millimetres(value):
    return value * 1e3


def pin_rows(pinout: dict) -> list:
    """x of the pins of the positive and of the negative row, in mm."""
    if pinout.get("numberRows", 2) != 2:
        raise Refused(f"{pinout['numberRows']} pin rows")
    per_row = pinout.get("numberPinsPerRow")
    if per_row is None:
        if pinout["numberPins"] % 2:
            raise Refused("an odd number of pins and no numberPinsPerRow")
        per_row = [pinout["numberPins"] // 2] * 2
    if "pitch" not in pinout or "rowDistance" not in pinout:
        raise Refused("the record states no footprint (pitch, rowDistance)")
    pitches = pinout["pitch"] if isinstance(pinout["pitch"], list) else [pinout["pitch"]] * 2
    if len(pitches) != 2 or len(per_row) != 2:
        raise Refused("pins per row and pitches do not match two rows")
    rows = []
    for n, pitch in zip(per_row, pitches):
        central = pinout.get("centralPitch")
        if central is not None and n % 2 == 0:
            half = [millimetres(central / 2 + i * pitch) for i in range(n // 2)]
            rows.append([-x for x in reversed(half)] + half)
        elif central is not None:
            raise Refused("a central pitch with an odd number of pins in a row")
        else:
            rows.append([millimetres((i - (n - 1) / 2) * pitch) for i in range(n)])
    return rows


def expand(blocks, rows) -> list:
    """[(index, x0, x1, r0, r1, d0, d1)] of every box, from blocks in the recipe frame."""
    out = []
    for i, b in enumerate(blocks):
        (x0, x1), (r0, r1), (d0, d1) = b["x"], b["r"], b["d"]
        for sign, pins in ((1, rows[0]), (-1, rows[1])):
            r = (r0, r1) if sign > 0 else (-r1, -r0)
            if b["at"] == "perPin":
                out += [(i, x + x0, x + x1, *r, d0, d1) for x in pins]
            elif b["at"] == "perRow":
                out.append((i, x0, x1, *r, d0, d1))
            elif b["at"] == "perCorner":
                out += [(i, x0, x1, *r, d0, d1), (i, -x1, -x0, *r, d0, d1)]
        if b["at"] == "perEnd":
            out += [(i, x0, x1, r0, r1, d0, d1), (i, -x1, -x0, r0, r1, d0, d1)]
        elif b["at"] == "single":
            out.append((i, x0, x1, r0, r1, d0, d1))
    return out


def stated_sizes(functional):
    """Sizes of the record centred on the column, in mm."""
    out = set()
    for label, v in functional["dimensions"].items():
        if label[0] in "sw":
            continue
        out |= {round(millimetres(q), 3) for q in (v.values() if isinstance(v, dict) else [v])}
    if functional["family"] in ("e", "er"):                # the tube is the bore and two walls
        wall = 2 * _limit(functional["dimensions"]["s1"], "max")
        out |= {round(_limit(functional["dimensions"][label], "max") + wall, 3) for label in "cf"}
    return out


# ---------------------------------------------------------------- origins

def origins(sheet, functional, given) -> dict:
    """Page position (pt) of r=0 (views A, C), x=0 (B: X2, C: X1) and d=0 (per view: DA, DB)."""
    k, pinout = sheet["scale"], functional["pinout"]
    rows = pin_rows(pinout)
    across = [((a + b) / 2, mm) for up, a, b, mm, _ in sheet["sizes"] if up]
    along = [((a + b) / 2, mm, a, b, x) for up, a, b, mm, x in sheet["sizes"] if not up]
    out, how = {}, []

    def shared(mids):
        votes = {m: sum(abs(m - q) < 0.35 for q in mids) for m in mids}
        best = max(votes, key=votes.get) if votes else None
        return best if best is not None and votes[best] > 1 else None

    row = millimetres(pinout["rowDistance"])
    out["R0"] = next((m for m, mm in across if abs(mm - row) < 0.02), None) or shared(
        [m for m, _ in across if m < 175])
    if given.get("R0"):
        out["R0"] = given["R0"]
    if out["R0"] is None:
        raise Refused("no printed size gives the column centre across the rows")
    right = [m for m, _ in across if m > out["R0"] + 30]
    votes = collections.Counter(round(m) for m in right)
    out["X2"] = given.get("X2") or (statistics.median(
        [m for m in right if abs(m - votes.most_common(1)[0][0]) < 1.1]) if votes else None)
    if out["X2"] is None:
        raise Refused("no printed size gives the column centre in view B")

    length = millimetres(pinout["pinDescription"]["dimensions"][-1])
    bases = [(b, x) for m, mm, a, b, x in along if abs(mm - length) < 0.02]
    if not bases:
        raise Refused("the sheet prints no pin length that matches the record's")
    out["base"], base_x = min(bases)
    seed = given.get("D0") or out["base"] + millimetres(pinout["railDistance"]) * k
    middle = (out["R0"] + out["X2"]) / 2
    stated = stated_sizes(functional)
    printed = {mm for *_, mm, _ in sheet["sizes"] if mm >= 2.4}
    for view in TOP_VIEWS:
        centre = out["R0"] if view == "A" else out["X2"]
        lines = [h for h in sheet["H"] if ((h[1] + h[2]) / 2 < middle) == (view == "A")
                 and abs(h[0] - seed) < 26 * k and h[2] - h[1] > 0.7 * k
                 and h[1] < centre + 8 * k and h[2] > centre - 8 * k]
        pairs = []
        for a, b in itertools.combinations(lines, 2):
            gap, mid = abs(b[0] - a[0]) / k, (a[0] + b[0]) / 2
            if abs(mid - seed) <= 1.6 * k:
                pairs += [(mid, mm) for mm in printed | stated if abs(gap - mm) < max(0.05, 0.004 * mm)]
        votes = {m: {mm for q, mm in pairs if abs(q - m) < 0.1 * k} for m, _ in pairs}
        votes = {m: v for m, v in votes.items() if any(abs(p - s) <= 0.45 + 0.01 * s for p in v for s in stated)}
        if view == "B" and functional["orientation"] == "horizontal":
            # this view looks into the bore; a pair of the bore beats one of the tube around it, which
            # can also be one tube line and one bore line
            bore = [_limit(functional["dimensions"][q], "max") for q in BORE.get(functional["family"], ())]
            inner = {m: v for m, v in votes.items() if any(abs(p - s) <= 0.45 for p in v & printed for s in bore)}
            votes = inner or votes
        if given.get("D" + view):
            pt, why = given["D" + view]
            out["D" + view] = pt
            how.append(f"{view}: {why}")
        elif votes:
            def different(sizes):                          # 22 and 22.1 are one size, not two
                sizes = sorted(sizes)
                return 1 + sum(b > 1.02 * a for a, b in zip(sizes, sizes[1:]))

            near = out.get("DA", seed)
            best = max(votes, key=lambda m: (different(votes[m]), -abs(m - near)))
            same = [m for m in votes if abs(m - best) < 0.1 * k]
            out["D" + view] = statistics.median(same)
            how.append(f"{view}: midline of {' '.join(f'{v:g}' for v in sorted(votes[best]))}")
        else:
            raise Refused(f"no pair of lines proves the column centre in view {view}")
    plan = [(m, mm) for m, mm, *_ in along if m > max(out["DA"], out["DB"]) + 12 * k]
    span = max(rows[0]) - min(rows[0])
    out["X1"] = given.get("X1") or next((m for m, mm in plan if abs(mm - span) < 0.06), None) or shared(
        [m for m, mm in plan if mm > 7])
    if out["X1"] is None:
        raise Refused("no printed size gives the column centre in the plan")
    out["how"] = "; ".join(how)
    # the pin length is printed beside one of the two views; its base belongs to that view's centre
    by = {"A": (out["DA"] - out["base"]) / k, "B": (out["DB"] - out["base"]) / k}
    if abs(by["A"] - by["B"]) < 0.06 or base_x < out["R0"]:
        out["standoff"] = by["A"]
    elif base_x > out["X2"]:
        out["standoff"] = by["B"]
    else:
        raise Refused("the views are shifted and the pin length is printed between them")
    return out


def check_pins_drawn(sheet, o, functional):
    """The pins must be drawn where the record puts them, in both upper views."""
    k, pinout = sheet["scale"], functional["pinout"]
    rows, r = pin_rows(pinout), millimetres(pinout["rowDistance"]) / 2
    wide = max(pinout["pinDescription"]["dimensions"][:2]) * 1e3
    tip = o["base"] - millimetres(pinout["pinDescription"]["dimensions"][-1]) * k
    level = o["base"] - 0.5 * (o["base"] - tip)
    # an extension line can run over one edge of a pin, so one edge at least is an object line
    above = [(v[0], kind) for kind in ("V", "thin_v") for v in sheet[kind] if v[1] < level < v[2]]

    def pin_at(page):
        near = [((x - page) / k, kind) for x, kind in above if abs(x - page) < (wide / 2 + 0.25) * k]
        return any(a < 0 < b and abs(a + b) < 0.4 and "V" in (p, q) for a, p in near for b, q in near)

    missing = [f"r {s * r:+.2f}" for s in (1, -1) if not pin_at(o["R0"] + s * r * k)]
    missing += [f"x {x:+.2f}" for x in sorted(set(rows[0]) | set(rows[1])) if not pin_at(o["X2"] + x * k)]
    if missing:
        raise Refused("the record's pins are not drawn at " + ", ".join(missing))


# ---------------------------------------------------------------- measuring the faces

def printed_positions(sheet, o):
    """axis, view -> [(page position, mm)] that printed sizes fix, walking from symmetric sizes."""
    k, out = sheet["scale"], {}
    middle = (o["R0"] + o["X2"]) / 2
    for view, axis, zero, upright, sign in (("A", "r", o["R0"], True, 1), ("C", "r", o["R0"], True, 1),
                                            ("B", "x", o["X2"], True, 1), ("C", "x", o["X1"], False, 1),
                                            ("A", "d", o["DA"], False, -1), ("B", "d", o["DB"], False, -1)):
        sizes = [s[1:4] for s in sheet["sizes"] if s[0] == upright]
        if upright:
            sizes = [s for s in sizes if ((s[0] + s[1]) / 2 < middle) == (axis == "r")]
        known = []
        for a, b, mm in sizes:
            if abs((a + b) / 2 - zero) < 0.08 * k:
                known += [(a, -sign * mm / 2, 0), (b, sign * mm / 2, 0)]
        for hop in (1, 2, 3):
            for a, b, mm in sizes:
                for here, there, step in ((a, b, mm), (b, a, -mm)):
                    if any(abs(q[0] - there) < 0.08 * k for q in known):
                        continue
                    starts = [q for q in known if abs(q[0] - here) < 0.08 * k and q[2] < hop]
                    if starts:
                        known.append((there, min(starts, key=lambda q: q[2])[1] + sign * step, hop))
        out[axis, view] = known
    return out


def measure(sheet, o, blocks, rows):
    """The blocks with every face on a line of the drawing, plus how each was found."""
    k, printed = sheet["scale"], printed_positions(sheet, o)
    middle = (o["R0"] + o["X2"]) / 2
    plan = max(o["DA"], o["DB"]) + 0.45 * (o["X1"] - max(o["DA"], o["DB"]))
    def view_of(x, y):
        return ("A" if x < middle else "B") if y < plan else ("C" if x < middle else None)
    lines = collections.defaultdict(list)
    for level, a, b in sheet["V"]:
        lines["V", view_of(level, (a + b) / 2)].append((level, a, b))
    for level, a, b in sheet["H"]:
        lines["H", view_of((a + b) / 2, level)].append((level, a, b))
    for level, a, b in sheet["hidden_v"]:
        lines["hidden V", view_of(level, (a + b) / 2)].append((level, a, b))
    for level, a, b in sheet["hidden_h"]:
        lines["hidden H", view_of((a + b) / 2, level)].append((level, a, b))
    # axis -> views: (view, line kind, zero, sign, axis the line runs along, its zero, its sign)
    shows = {"r": [("A", "V", o["R0"], 1, "d", o["DA"], -1), ("C", "V", o["R0"], 1, "x", o["X1"], 1)],
             "x": [("B", "V", o["X2"], 1, "d", o["DB"], -1), ("C", "H", o["X1"], 1, "r", o["R0"], 1)],
             "d": [("A", "H", o["DA"], -1, "r", o["R0"], 1), ("B", "H", o["DB"], -1, "x", o["X2"], 1)]}
    measured, notes, problems, sure = [], [], [], {}
    count = collections.Counter()
    AXIS = {"x": 1, "r": 3, "d": 5}
    for i, b in enumerate(blocks):
        boxes = expand([b], rows)
        faces = {}
        for axis, side in itertools.product("xrd", (0, 1)):
            face, target = f"{axis}{side}", b[axis][side]
            if face in b.get("joint", {}):
                continue
            found = {}
            for view, kind, zero, sign, along, zero2, sign2 in shows[axis]:
                hits = []
                for box in boxes:
                    lo, hi = box[AXIS[along]], box[AXIS[along] + 1]
                    # the mirrored repetition turns the face over
                    values = box[AXIS[axis]], box[AXIS[axis] + 1]
                    flipped = (axis == "r" and b["at"] in ("perPin", "perRow", "perCorner") and box[3] + box[4] < 0) or \
                              (axis == "x" and b["at"] in ("perEnd", "perCorner") and box[1] + box[2] < 0)
                    want = values[1 - side] if flipped else values[side]
                    for level, a, c in lines[kind, view]:
                        at = sign * (level - zero) / k
                        if abs(at - want) > SNAP:
                            continue
                        s, e = sorted((sign2 * (a - zero2) / k, sign2 * (c - zero2) / k))
                        cover = min(e, hi) - max(s, lo)
                        if cover > (0 if face in b.get("notch", {}) else min(0.25 * (hi - lo), 0.8) - 1e-9):
                            hits.append((abs(at - want), (at - want) * (-1 if flipped else 1), level, want, flipped))
                if hits:
                    off = min(hits)
                    near = [h for h in hits if abs(h[1] - off[1]) < 0.1]
                    value = target + statistics.median(h[1] for h in near)
                    # a printed position of that very line?
                    prints = [(-(q - h[3]) if h[4] else q - h[3]) + target
                              for h in near for pos, q, _ in printed[axis, view] if abs(pos - h[2]) < 0.06 * k]
                    good = [q for q in prints if abs(q - value) <= PRINTED]
                    found[view] = (value, statistics.median(good) if good else None)
                    if prints and not good:
                        notes.append(f"block {i} {face}: printed {prints[0]:.2f}, drawn {value:.2f}")
            if face in b.get("notch", {}):
                notes.append(f"block {i} {face}: bottom of rounded notches; {b['notch'][face]}")
            if face in b.get("corner", {}):
                # a slanted part starts there: the end of an object line that lies on another face
                for view, kind, zero, sign, along, zero2, sign2 in shows[axis]:
                    ends = [sign * (end - zero) / k for level, a, c in lines["H" if kind == "V" else "V", view]
                            + lines["hidden H" if kind == "V" else "hidden V", view]
                            if c - a > 0.5 * k
                            and any(abs(sign2 * (level - zero2) / k - v) <= SNAP for v in b[along])
                            for end in (a, c)]
                    ends = [abs(e) for e in ends if abs(abs(e) - abs(target)) <= SNAP]
                    if ends:
                        found[view] = (math.copysign(min(ends, key=lambda e: abs(e - abs(target))), target), None)
                notes.append(f"block {i} {face}: end of a drawn line; {b['corner'][face]}")
            if face in b.get("view", {}):
                view, why = b["view"][face]
                if view not in found:
                    problems.append(f"block {i} {face}: no line in view {view} near {target}")
                    continue
                notes.append(f"block {i} {face}: " + ", ".join(f"{v} {q[0]:.2f}" for v, q in sorted(found.items())) + f"; {why}")
                found = {view: found[view]}
            if not found:
                problems.append(f"block {i} {face}: no object line within {SNAP} mm of {target}")
                continue
            values = [q[0] for q in found.values()]
            if max(values) - min(values) > VIEWS:
                problems.append(f"block {i} {face}: the views disagree, " + ", ".join(f"{v} {q[0]:.2f}" for v, q in found.items()))
                continue
            prints = [q[1] for q in found.values() if q[1] is not None]
            faces[face] = prints[0] if prints else statistics.mean(values)
            sure[i, face] = bool(prints)
            count["printed" if prints else "measured"] += 1
        measured.append(faces)
    # two blocks that meet on one line of the drawing share that face exactly
    for axis in "xrd":
        ends = sorted((abs(f[face]), i, face) for i, f in enumerate(measured) for face in f
                      if face[0] == axis and not (axis == "x" and blocks[i]["at"] == "perPin"))
        while ends:
            group = [e for e in ends if e[0] - ends[0][0] <= SAME_LINE]
            ends = ends[len(group):]
            best = [e[0] for e in group if sure[e[1], e[2]]] or [e[0] for e in group]
            for _, i, face in group:
                measured[i][face] = math.copysign(statistics.median(best), measured[i][face])
    for i, b in enumerate(blocks):
        for face, (other, why) in b.get("joint", {}).items():
            j, f = other.split(".")
            if f not in measured[int(j)]:
                problems.append(f"block {i} {face}: joint to {other}, which is not measured")
            else:
                measured[i][face] = measured[int(j)][f]
                count["joint"] += 1
    if problems:
        raise Refused("; ".join(problems))
    out = []
    for b, f in zip(blocks, measured):
        out.append(dict(at=b["at"], **{a: [round(f[a + "0"], 2), round(f[a + "1"], 2)] for a in "xrd"}))
        for a in "xrd":
            if b[a][0] == -b[a][1]:                         # symmetric by its recipe: one half size
                half = round((f[a + "1"] - f[a + "0"]) / 2, 2)
                out[-1][a] = [-half, half]
            if out[-1][a][1] - out[-1][a][0] <= 0.05:
                raise Refused(f"a block has no size along {a}: {out[-1]}")
    return out, count, notes


# ---------------------------------------------------------------- record form and checks

def to_record(blocks, orientation):
    out = []
    for b in blocks:
        size = [b[a][1] - b[a][0] for a in "xrd"]
        mid = [(b[a][1] + b[a][0]) / 2 for a in "xrd"]
        if orientation == "vertical":                       # y = -d, z = r
            dims, at = (size[0], size[2], size[1]), (mid[0], -mid[2], mid[1])
        else:                                               # y = r, z = -d
            dims, at = (size[0], size[1], size[2]), (mid[0], mid[1], -mid[2])
        out.append({"placement": b["at"], "dimensions": [round(v * 1e-3, 8) for v in dims],
                    "coordinates": [round(v * 1e-3, 8) + 0.0 for v in at]})
    return out


def from_record(record_blocks, orientation):
    out = []
    for b in record_blocks:
        s, c = [millimetres(v) for v in b["dimensions"]], [millimetres(v) for v in b["coordinates"]]
        if orientation == "vertical":
            s, c = (s[0], s[2], s[1]), (c[0], c[2], -c[1])
        else:
            c = (c[0], c[1], -c[2])
        out.append(dict(at=b["placement"], **{a: [m - q / 2, m + q / 2] for a, m, q in zip("xrd", c, s)}))
    return out


def _limit(v, end):
    if not isinstance(v, dict):
        return millimetres(v)
    values = [v[q] for q in ("minimum", "nominal", "maximum") if q in v]
    if not values:
        raise ValueError(f"no size in {v}")
    return millimetres(values[0] if end == "min" else values[-1])


def former_model(functional):
    """Half length, half window, flange half size (across, depth) and tube, in mm; round or square."""
    d = functional["dimensions"]
    q = lambda label: _limit(d[label], "max")
    if functional["family"] == "etd":
        return dict(outer=q("h1") / 2, window=q("h2") / 2, flange=q("d1") / 2, tube=q("d2") / 2, round=True)
    if functional["family"] in ("e", "er"):
        wall = q("s1")
        return dict(outer=q("l2") / 2, window=q("l2") / 2 - q("s2"), flange=q("e") / 2,
                    tube=q("f") / 2 + wall, round=functional["family"] == "er")
    raise Refused(f"no former model for family {functional['family']}")


def check(blocks, functional, core):
    """Problems of the rail, as text. Boxes here are (x, u, w): u along the column, w across it."""
    rows, vertical = pin_rows(functional["pinout"]), functional["orientation"] == "vertical"
    boxes = [b[1:] for b in expand(blocks, rows)]
    turn = (lambda b: (b[0], b[1], b[4], b[5], b[2], b[3])) if vertical else (lambda b: b)
    solids = [turn(b) for b in boxes]                       # x0 x1 | along the column | across
    problems = []

    def inside_gap(lo, hi, half):                           # overlap of [lo, hi] with [-half, half]
        return min(hi, half) - max(lo, -half)

    c = {a: _limit(v, "max") for a, v in core["dimensions"].items()}
    c_min = {a: _limit(v, "min") for a, v in core["dimensions"].items()}
    round_window = core["family"] in ("etd", "er")
    cut = 0
    for x0, x1, u0, u1, w0, w1 in solids:
        depth = min(inside_gap(x0, x1, c["A"] / 2), inside_gap(u0, u1, c["B"]), inside_gap(w0, w1, c["C"] / 2))
        if depth <= 0.01:
            continue
        # the part within the core's outline is free only in the winding window
        X = max(abs(max(x0, -c["A"] / 2)), abs(min(x1, c["A"] / 2)))
        U = max(abs(max(u0, -c["B"])), abs(min(u1, c["B"])))
        W = max(abs(max(w0, -c["C"] / 2)), abs(min(w1, c["C"] / 2)))
        reach = math.hypot(X, W) if round_window else X
        if U > c_min["D"] + 0.01 or reach > c_min["E"] / 2 + 0.01:
            cut = max(cut, depth)
    if cut:
        problems.append(f"a block cuts {cut:.2f} mm into the core at its maximum size")

    f = former_model(functional)
    def radial_gap(x0, x1, w0, w1, radius, is_round):       # distance from the column axis past radius
        dx, dw = max(x0, -x1, 0), max(w0, -w1, 0)
        return (math.hypot(dx, dw) if is_round else max(dx, dw)) - radius
    intrusion = max((min(inside_gap(u0, u1, f["window"]), -radial_gap(x0, x1, w0, w1, f["flange"], f["round"]))
                     for x0, x1, u0, u1, w0, w1 in solids), default=0)
    if intrusion > WINDOW_TOLERANCE:
        problems.append(f"a block enters the winding window by {intrusion:.2f} mm")

    thick = millimetres(min(functional["pinout"]["pinDescription"]["dimensions"][:2])) / 2
    half_row = millimetres(functional["pinout"]["rowDistance"]) / 2
    reached, floating = set(), []
    for sign, pins in ((1, rows[0]), (-1, rows[1])):
        for x in pins:
            tops = [b[5] for b in boxes if b[0] - thick < x < b[1] + thick
                    and b[2] - thick < sign * half_row < b[3] + thick]
            if not tops:
                floating.append(f"{x:+.2f}/{sign * half_row:+.2f}")
            else:
                reached.add(round(max(tops), 2))
    if floating:
        problems.append(f"{len(floating)} pins meet no block (x/r {floating[0]})")

    def distance(a, b):
        return math.sqrt(sum(max(a[2 * i] - b[2 * i + 1], b[2 * i] - a[2 * i + 1], 0) ** 2 for i in range(3)))
    def to_former(b):
        x0, x1, u0, u1, w0, w1 = b
        best = math.inf
        for lo, hi in ((f["window"], f["outer"]), (-f["outer"], -f["window"])):
            best = min(best, math.hypot(max(u0 - hi, lo - u1, 0),
                                        max(radial_gap(x0, x1, w0, w1, f["flange"], f["round"]), 0)))
        tube = math.hypot(max(u0 - f["outer"], -f["outer"] - u1, 0),
                          max(radial_gap(x0, x1, w0, w1, f["tube"], f["round"]), 0))
        return min(best, tube)
    joined = {i for i, b in enumerate(solids) if to_former(b) <= JOINED}
    while True:
        more = {i for i, b in enumerate(solids) if i not in joined
                and any(distance(b, solids[j]) <= 0.02 for j in joined)}
        if not more:
            break
        joined |= more
    loose = [i for i in range(len(solids)) if i not in joined]
    if loose:
        problems.append(f"{len(loose)} of {len(solids)} blocks are not joined to the former")
    return problems, sorted(reached)


def counter_check(sheet, o, recipe_blocks, blocks, functional, core):
    """A rail moved by 3 mm: in how many of the 6 directions the geometry checks reject it, and the drawing."""
    rejected, undrawn = 0, 0
    for axis, sign in itertools.product("xrd", (1, -1)):
        moved = [dict(b) for b in blocks]
        for b in moved:
            b[axis] = [b[axis][0] + 3 * sign, b[axis][1] + 3 * sign]
        rejected += bool(check(moved, functional, core)[0])
        wrong = [dict(b, **{axis: [b[axis][0] + 3 * sign, b[axis][1] + 3 * sign]}) for b in recipe_blocks]
        try:
            measure(sheet, o, wrong, pin_rows(functional["pinout"]))
        except Refused:
            undrawn += 1
    return rejected, undrawn


def schema_validator(peas: Path):
    import jsonschema
    import referencing
    import referencing.jsonschema
    resources = []
    for folder in (ROOT / "schemas", peas):
        for p in sorted(folder.rglob("*.json")):
            content = json.loads(p.read_text(encoding="utf-8"))
            if isinstance(content, dict) and "$id" in content:
                resources.append((content["$id"], referencing.Resource.from_contents(
                    content, default_specification=referencing.jsonschema.DRAFT202012)))
    schema = json.loads((ROOT / "schemas/magnetic/bobbin.json").read_text(encoding="utf-8"))
    return jsonschema.Draft202012Validator(schema, registry=referencing.Registry().with_resources(resources))


# ---------------------------------------------------------------- overlay, to be looked at

def overlay(pdf: Path, sheet, o, blocks, rows, out: Path):
    from PIL import Image, ImageDraw
    k = sheet["scale"]
    boxes = expand(blocks, rows)
    reach = lambda i: max(max(abs(b[i]), abs(b[i + 1])) for b in boxes) + 2
    X, R, D = reach(1), reach(3), reach(5) + 3
    low = min(min(b[5] for b in boxes), 0) - 3
    frames = {"A": (o["R0"], o["DA"], -1, 3, 5, (-R, R), (low, D)), "B": (o["X2"], o["DB"], -1, 1, 5, (-X, X), (low, D)),
              "C": (o["R0"], o["X1"], 1, 3, 1, (-R, R), (-X, X))}
    z = min(1300 / ((2 * R + 2 * X) * k), 12)
    colours = [(225, 30, 30), (20, 90, 230), (0, 150, 60), (200, 120, 0), (150, 0, 180), (0, 150, 170)]
    pages = {}
    for view, (h, v, sign, i, j, (h0, h1), (v0, v1)) in frames.items():
        left = h + h0 * k
        top = v + min(sign * v0, sign * v1) * k
        wide, high = (h1 - h0) * k, (v1 - v0) * k
        png = subprocess.run(["pdftoppm", "-r", f"{72 * z}", "-png", "-singlefile", "-x", str(round(left * z)),
                              "-y", str(round(top * z)), "-W", str(round(wide * z)), "-H", str(round(high * z)), str(pdf)],
                             capture_output=True, check=True).stdout
        im = Image.open(io.BytesIO(png)).convert("RGB")
        draw = ImageDraw.Draw(im, "RGBA")
        for b in boxes:
            c = colours[b[0] % len(colours)]
            ys = sorted((v + sign * b[j] * k, v + sign * b[j + 1] * k))
            draw.rectangle([(h + b[i] * k - left) * z, (ys[0] - top) * z, (h + b[i + 1] * k - left) * z,
                            (ys[1] - top) * z], fill=c + (45,), outline=c + (255,), width=1)
        for mm in range(math.ceil(h0), math.floor(h1) + 1):
            at = (mm - h0) * k * z
            draw.line((at, 0, at, 10 if mm % 5 == 0 else 4), fill=(230, 0, 0))
            if mm % 5 == 0:
                draw.text((at + 2, 6), f"{'x' if view == 'B' else 'r'}{mm}", fill=(230, 0, 0))
        for mm in range(math.ceil(v0), math.floor(v1) + 1):
            at = (v + sign * mm * k - top) * z
            draw.line((0, at, 10 if mm % 5 == 0 else 4, at), fill=(0, 60, 230))
            if mm % 5 == 0:
                draw.text((12, at - 6), f"{'x' if view == 'C' else 'd'}{mm}", fill=(0, 60, 230))
        pages[view] = im
    a, b, c = pages["A"], pages["B"], pages["C"]
    sheet_im = Image.new("RGB", (max(a.width + b.width + 10, c.width), max(a.height, b.height) + c.height + 10), "white")
    sheet_im.paste(a, (0, 0))
    sheet_im.paste(b, (a.width + 10, 0))
    sheet_im.paste(c, (0, max(a.height, b.height) + 10))
    sheet_im.save(out)


# ---------------------------------------------------------------- main

FIELDS = ["name", "reference", "sheet", "status", "reason", "types", "faces_printed", "faces_measured", "faces_joint",
          "approximated", "pin_gap_mm", "standoff_drawn_mm", "railDistance_mm", "centre", "views_offset_mm", "checks",
          "notes", "blocks_mm"]


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--sheets", type=Path, required=True)
    parser.add_argument("--peas", type=Path, required=True)
    parser.add_argument("--report", type=Path, required=True)
    parser.add_argument("--only", help="sheets, comma separated; the report keeps the rows of the others")
    parser.add_argument("--overlays", type=Path)
    parser.add_argument("--counter-check", action="store_true")
    parser.add_argument("--write", action="store_true")
    args = parser.parse_args()

    recipes = json.loads(RECIPES.read_text(encoding="utf-8"))
    cores = {}
    for line in (ROOT / "data/core_shapes.ndjson").read_text(encoding="utf-8").splitlines():
        if line.strip():
            core = json.loads(line)
            for name in [core["name"], *core.get("aliases", [])]:
                cores.setdefault(name, core)
    validator = schema_validator(args.peas)
    only = set(args.only.split(",")) if args.only else None
    with DATA.open(encoding="utf-8", newline="") as f:
        lines = f.read().split("\n")
    cache, rows, counts = {}, [], collections.Counter()
    for i, line in enumerate(lines):
        if '"Norwe"' not in line:
            continue
        record = json.loads(line)
        if record.get("manufacturerInfo", {}).get("name") != "Norwe":
            continue
        functional, info = record["functionalDescription"], record["manufacturerInfo"]
        file = info["datasheetUrl"].rsplit("/", 1)[-1].lower().removesuffix(".pdf")
        recipe = recipes.get(file)
        if recipe is None or (only and file not in only):
            continue
        row = {"name": record["name"], "reference": info["reference"], "sheet": file + ".pdf"}
        rows.append(row)
        try:
            refusal = recipe.get("refuse", {})
            reason = refusal.get(info["reference"]) or refusal.get("*")
            if reason:
                raise Refused(reason)
            if "same" not in recipe and "blocks" not in recipe:
                raise Refused("no recipe yet")
            blocks = recipes[recipe["same"]]["blocks"] if "same" in recipe else recipe["blocks"]
            given = recipe.get("origin", {})
            if "same" in recipe:
                given = recipes[recipe["same"]].get("origin", {})
            if file not in cache:
                cache[file] = read_sheet(args.sheets / f"{file}.pdf")
            sheet = cache[file]
            o = origins(sheet, functional, given)
            row.update(centre=o["how"], views_offset_mm=round((o["DB"] - o["DA"]) / sheet["scale"], 2),
                       standoff_drawn_mm=round(o["standoff"], 2),
                       railDistance_mm=round(millimetres(functional["pinout"]["railDistance"]), 2))
            check_pins_drawn(sheet, o, functional)
            pins = pin_rows(functional["pinout"])
            def draw(shown, name):
                if args.overlays:
                    args.overlays.mkdir(parents=True, exist_ok=True)
                    overlay(args.sheets / f"{file}.pdf", sheet, o, shown, pins, args.overlays / f"{name}.png")

            try:
                final, count, notes = measure(sheet, o, blocks, pins)
            except Refused:
                draw(blocks, f"{file}-NOT-MEASURED")
                raise
            draw(final, file)
            if recipe.get("note"):
                notes.insert(0, recipe["note"])
            row.update(types=len(final), faces_printed=count["printed"], faces_measured=count["measured"],
                       faces_joint=count["joint"], notes=" | ".join(notes),
                       approximated="; ".join(f"block {n}: {b['approx']}" for n, b in enumerate(blocks) if "approx" in b),
                       blocks_mm=" ".join(f"{b['at']}:x{b['x']}r{b['r']}d{b['d']}".replace(" ", "") for b in final))
            if functional["shape"] not in cores:
                raise Refused(f"core shape {functional['shape']} is not in the catalogue")
            core = cores[functional["shape"]]
            functional["pinout"]["railBlocks"] = to_record(final, functional["orientation"])
            stored = from_record(functional["pinout"]["railBlocks"], functional["orientation"])
            problems, reached = check(stored, functional, core)
            problems += [f"schema: {e.message[:120]}" for e in validator.iter_errors(record)]
            row["pin_gap_mm"] = " ".join(f"{o['standoff'] - d:.2f}" for d in reached)
            if problems:
                raise Refused("; ".join(problems))
            row["checks"] = "schema, core, window, pins, joined"
            if args.counter_check:
                rejected, undrawn = counter_check(sheet, o, blocks, stored, functional, core)
                row["checks"] += f"; rail moved 3 mm: rejected by the checks in {rejected} of 6 directions, by the drawing in {undrawn}"
                if not rejected or undrawn < 6:
                    raise RuntimeError(f"{record['name']}: a rail moved by 3 mm is not rejected")
        except Refused as e:
            row.update(status="refused", reason=str(e))
            counts["refused"] += 1
            if args.write and "railBlocks" in json.loads(line)["functionalDescription"]["pinout"]:
                raise RuntimeError(f"{record['name']} is refused ({e}) but the record already states railBlocks")
            print(f"refused {info['reference']:12} {file}: {e}")
            continue
        row["status"] = "written"
        counts["written"] += 1
        end = "\r" if line.endswith("\r") else ""
        lines[i] = json.dumps(record, ensure_ascii=False) + end
        original = json.loads(line)
        if json.dumps(original, ensure_ascii=False) + end != line:
            raise RuntimeError(f"{record['name']}: the line does not survive a JSON round trip byte for byte")

    kept = []
    if only and args.report.exists():
        with args.report.open(encoding="utf-8", newline="") as f:
            done = {r["reference"] for r in rows}
            kept = [r for r in csv.DictReader(f) if r["reference"] not in done]
    with args.report.open("w", newline="", encoding="utf-8") as f:
        writer = csv.DictWriter(f, FIELDS, restval="")
        writer.writeheader()
        writer.writerows(sorted(kept + rows, key=lambda r: (r["sheet"], r["reference"])))
    if args.write:
        with DATA.open("w", encoding="utf-8", newline="") as f:
            f.write("\n".join(lines))
    print(dict(counts))


if __name__ == "__main__":
    main()
