#!/usr/bin/env python3
"""
fitcheck: does the board fit the case? The board is schnecke-board.stl
(from its STEP model) if present, else boxes from its footprints. Renders the tray and the lid in place with OpenSCAD, then
tests points all over the board's surface for being inside either part.

    python3 fitcheck.py            (needs openscad, and: pip install trimesh rtree)
"""
import subprocess, sys, tempfile, os
import numpy as np, trimesh

here = os.path.dirname(os.path.abspath(__file__))
scad = os.path.join(here, "schnecke.scad")
tmp = tempfile.mkdtemp()
parts = {}
for p in ("bottom_asm", "lid_asm"):
    out = os.path.join(tmp, p + ".stl")
    subprocess.run(["openscad", "-q", "-D", 'part="%s"' % p, "-o", out, scad], check=True)
    parts[p] = trimesh.load(out)
    if not parts[p].is_watertight:
        sys.exit("%s is not watertight" % p)

# the board: its STEP model as schnecke-board.stl if there is one, else
# the footprint boxes of schnecke.scad
stl = os.path.join(here, "schnecke-board.stl")
if not os.path.exists(stl):
    stl = os.path.join(tmp, "board.stl")
    subprocess.run(["openscad", "-q", "-D", 'part="board"', "-o", stl, scad], check=True)
    print("board: from the footprints (no schnecke-board.stl)")
board = trimesh.load(stl)
pts = np.vstack([board.vertices, trimesh.sample.sample_surface(board, 200000)[0]])
bad = 0
for name, m in parts.items():
    inside = m.contains(pts)
    n = int(inside.sum())
    bad += n
    if n:
        q = pts[inside]
        print("%s: %d points of the board inside, x %.2f..%.2f y %.2f..%.2f z %.2f..%.2f"
              % (name, n, *[f(q[:, k]) for k in range(3) for f in (np.min, np.max)]))
    # the smallest gap from the board to this part
    d = trimesh.proximity.signed_distance(m, pts[::40])
    print("%s: closest approach %.2f mm" % (name, -d.max()))

print("fit: %s" % ("OK" if not bad else "COLLISIONS"))
sys.exit(1 if bad else 0)
