# Schnecke enclosure

A two-part 3D-printable case for the production Schnecke (**mmd**,
`mmd.kicad_pcb`, USB-C). It is a tray and a lid, held together by two
M2.5 bolts through the board's mounting holes (H1, H2). The USB-C
receptacle is open at one end. The MMOD/Sechs socket is open at the other,
so a module plugs straight in. The LED shows through a hole, the button is
pressed through a flexible tab in the lid, and J2 (the first-flash
header) stays inside. The lid carries Machdyne's "///", the name and a
pin-1 triangle.

| File | |
|---|---|
| `schnecke.scad` | the model, in OpenSCAD; every measure is a parameter at the top |
| `schnecke-bottom.stl` | the tray, floor down |
| `schnecke-lid.stl` | the lid, already turned over: top face down |
| `schnecke-board.stl` | the board with its parts, from its STEP model (`mmd.step`), in the case's coordinates: for the renders and the fit check |
| `fitcheck.py` | the fit check (below) |
| `render-*.png` | previews: assembly, exploded, parts, top, both ends, sections |

Outside: 28.5 x 28.5 x 10.2 mm. The height follows from the bolt: the case
is the bolt's length plus 0.2 mm, so the bolt never stands out.

## Parts

| Qty | Part |
|---|---|
| 2 | M2.5 x 10 countersunk bolt (DIN 965 / ISO 7046) |
| 2 | M2.5 hex nut (DIN 934, 5 mm across flats, 2 mm thick) |

## Status: first print fitted; nub shortened for the second

The outline, the holes and the parts' positions come from the PCB file
(`mmd.kicad_pcb`), the heights from the board's STEP model (`mmd.step`,
KiCad's 3D models), which confirmed them:

| Parameter | Value | What |
|---|---|---|
| `usbc_h` | 3.3 | the USB-C receptacle (HRO TYPE-C-31-M-12) above the board (3.31 in the model) |
| `usbc_zc`, `plug_w`, `plug_h` | 1.6, 13, 7.4 | the recess at the USB-C end, so a cable's plug (overmold at most 12.35 x 6.5 mm) goes fully in; below it the wall and the floor are whole |
| `socket_h` | 2.54 | the angled 6-pin socket's body above the board |
| `btn_h` | 1.6 | the button (Omron B3U-1000P) |
| `nub_gap` | 0.8 | the tab's nub ends this far above the button (first print: 0.3) |
| `lead_clear` | 2.0 | room below the board: the socket's leads (1.7 mm in the model) |
| `fit` | 0.15 | clearance per side; 0.1-0.25 depending on the printer |
| `bolt_len` | 10 | the bolt; change it and the case's height follows (`floor_t` is echoed) |
| `nut_af`, `nut_h` | 5.0, 2.0 | the nut pocket |
| `logo`, `label` | true, "SCHNECKE" | the lid's marks |

**The fit check.** `python3 fitcheck.py` renders both parts in place with
OpenSCAD, then tests 200,000 points on the board model's surface for
being inside either part (without `schnecke-board.stl`, it uses boxes
from the footprints, `board_model = false`):

```
bottom_asm: closest approach 0.00 mm      (the board rests on the bosses)
lid_asm: closest approach 0.13 mm         (the bosses and the rib on the socket)
fit: OK
```

`schnecke-board.stl` was made from `mmd.step` with OpenCASCADE (pip
install cadquery-ocp), moved by (-100, +125, -1.595) into the case's
coordinates. For a new board revision:

```
python3 -c "
import sys
from OCP.STEPControl import STEPControl_Reader
from OCP.BRepMesh import BRepMesh_IncrementalMesh
from OCP.StlAPI import StlAPI_Writer
from OCP.gp import gp_Trsf, gp_Vec
from OCP.BRepBuilderAPI import BRepBuilderAPI_Transform
r = STEPControl_Reader(); r.ReadFile('mmd.step'); r.TransferRoots()
t = gp_Trsf(); t.SetTranslation(gp_Vec(-100, 125, -1.595))
s = BRepBuilderAPI_Transform(r.OneShape(), t, True).Shape()
BRepMesh_IncrementalMesh(s, 0.02, False, 0.3, True)
StlAPI_Writer().Write(s, 'schnecke-board.stl')"
```

## The button

The button (an Omron B3U-1000P) is pressed through a tab cut into the
lid on three sides, with a nub under it. On the first print the nub
ended 0.3 mm above the button, and the button stayed pressed once the
bolts were tight (tightening pulls the lid down a little). The nub is
now 0.5 mm shorter: it ends 0.8 mm above the button (`nub_gap`). If the
button is still pressed with the bolts tight, raise `nub_gap`; if it is
hard to press, lower it. `button = "hole"` makes a hole for a pin
instead.

## Before assembly

- **J2 must stay empty**, or hold at most a flat 2-pin header: there is
  no room for a pin socket under the lid. For the first flash, hold a
  2-pin header in J2's holes (or use pogo pins). After that, updates go
  over USB (docs/bootloader.md).
- Trim the leads under the board to 1.8 mm or less.
- Flash and check the board first (docs/boards/schnecke-hwtest.md, F1-F2
  and B1-B3): once closed, only USB and the button are reachable.

## Printing

- PETG or PLA, 0.2 mm layers (0.12 mm improves the logo and the label),
  3 perimeters, no supports, no brim.
- The tray prints floor down: the nut pockets open on the bed side, as
  bridged hexagons. The lid prints top down, with the logo, the label and
  the pin-1 mark on the bed.
- The flexible tab needs PETG, or PLA with 100 % infill around it.

```
openscad -D 'part="bottom"' -o schnecke-bottom.stl schnecke.scad
openscad -D 'part="lid"'    -o schnecke-lid.stl schnecke.scad
openscad -D 'part="assembly"' schnecke.scad      # with the bolts and nuts
openscad -D 'part="exploded"' schnecke.scad
openscad -D 'part="section"' -D board_model=false schnecke.scad   # cut through H2 and the button
python3 fitcheck.py                                # needs: pip install trimesh rtree
```

## Assembly

1. Press the two nuts into the hexagonal pockets under the tray.
2. Lay the board in the tray, components up, the USB-C receptacle at the
   open end. It rests on the two bosses under its holes and on a rail
   under the socket.
3. Put the lid on. Its lip goes inside the tray's wall.
4. Put the bolts through the lid's countersinks and the board's holes,
   into the nuts. Tighten until the heads are flush.
5. Press the tab: the button should click, and only then.

The triangle on the lid marks pin 1 of the socket (A for Sechs, SS for
MMOD). The holes' pads are on GND, so the bolts are grounded.

## What to check on the next print

| # | Check | If not |
|---|---|---|
| E1 | The nuts go into their pockets and stay | larger `nut_fit` (or a drop of glue) |
| E2 | The board drops in and lies flat on the bosses | trim the leads further, or larger `lead_clear` |
| E3 | The lid closes fully, the bolts go in, nothing presses hard | measure `usbc_h` and `socket_h`, change them, and run `fitcheck.py` |
| E4 | A USB-C cable plugs fully in, either way round (its overmold sits in the recess) | report how far it stays out |
| E5 | An MMOD and a Sechs module plug in fully and come out | report where they catch |
| E6 | The button clicks through the tab, and only when pressed, also with the bolts tight | pressed all the time: larger `nub_gap`; hard to press: smaller |
| E7 | The LED is visible: steady, flickering, blinking | larger hole |
| E8 | Hold the button while plugging in: bootloader (B3 in the hardware tests) | |
