/*
 * Schnecke enclosure: a two-part, 3D-printable case for the Schnecke,
 * production board "mmd" (V1, USB-C; mmd.kicad_pcb), held together by
 * two M2.5 countersunk bolts through the board's mounting holes, with
 * nuts in the tray. See README.md.
 *
 * Coordinates: the board's top surface is z = 0; KiCad's (100, 125) is
 * the origin (x = x_kicad - 100, y = 125 - y_kicad: KiCad's y points
 * down, here up), so the top view matches KiCad's.
 *
 *   part = "bottom"   the tray (as printed: floor down)
 *   part = "lid"      the lid (as printed: turned over, top down)
 *   part = "both"     both, as printed
 *   part = "assembly" with the board (schnecke-board.stl if board_model,
 *                     else boxes from the footprints)
 *   part = "exploded", "section" (section_y), "bottom_asm", "lid_asm"
 *
 *   openscad -D 'part="bottom"' -o schnecke-bottom.stl schnecke.scad
 */

part = "both";
board_model = true;     // import schnecke-board.stl (from mmd.step); false: footprint boxes
section_y = 21.5;

/* ---- the parts' heights above the board (check: README.md) ---- */
usbc_h = 3.3;       // USB-C receptacle (HRO TYPE-C-31-M-12), top-mount: 3.31 in mmd.step
usbc_zc = 1.6;      // the middle of its opening, above the board
plug_w = 13;        // the recess for a cable's plug: width
plug_h = 7.4;       //   and height
socket_h = 2.54;    // the angled 6-pin socket
btn_h = 1.6;        // Omron B3U-1000P
nub_gap = 0.8;      // the nub's end above the button (first print: 0.3: pressed once the bolts were tight)
lead_clear = 2.0;   // below the board: the socket's leads, the USB-C shell's tabs
fit = 0.15;         // clearance per side

/* ---- the bolts: M2.5 countersunk (DIN 965 / ISO 7046), hex nuts (DIN 934) ---- */
bolt_len = 10;      // M2.5 x 10: the case's height follows from it
bolt_d = 2.8;       // clearance hole
head_d = 5.0;       // the countersink's top diameter (head 4.7)
nut_af = 5.0;       // across flats
nut_h = 2.0;
nut_fit = 0.15;

/* ---- the case ---- */
wall = 1.6;
lid_t = 1.2;
r_board = 5;        // the board's corner radius
split = 2.0;        // where the halves meet, above the board's top
lip = 1.5;
button = "flexure"; // "flexure" or "hole"
label = "SCHNECKE";
logo = true;        // Machdyne's "///"

$fn = 48;

/* ---- the board (mmd.kicad_pcb) ---- */
bw = 25; bd = 25; bt = 1.6;
function k(xk, yk) = [xk - 100, 125 - yk];
holes = [k(110, 103.5), k(110, 121.5)];             // H1, H2: 2.7 mm, pad 4.7 mm
usbc = [[-0.95, 7.805], [6.35, 16.745]];            // body (J3, footprint F.Fab)
usbc_yc = (usbc[0][1] + usbc[1][1]) / 2;
sock = [[17.42, 4.905], [25.93, 20.145]];           // the socket body (MMOD1)
pin1 = k(115.9, 106.125);                           // socket pin 1 (A, SS)
btn = k(105, 103.5);                                // SW3
led = k(120.825, 102.15);                           // D1

ceil_z = max(usbc_h, socket_h) + 0.2;               // the lid's inside
top_z = ceil_z + lid_t;
// the floor makes the case as tall as the bolt is long, plus 0.2
floor_t = bolt_len + 0.2 - (top_z + bt + lead_clear);
bot_z = -bt - lead_clear - floor_t;
nut_depth = nut_h + 0.4;                            // the nut sits 0.4 into the case
echo(str("case height ", top_z - bot_z, " mm, floor ", floor_t, " mm; M2.5x", bolt_len,
         " countersunk; its end ", 0.2, " mm inside the bottom, through the whole nut"));
assert(floor_t >= 0.8, "the bolt is too short for the case: a longer bolt_len");

o = wall + fit;

module rr(x, y, w, d, r, h) {
	translate([x, y, 0]) linear_extrude(h) offset(r) offset(-r) square([w, d]);
}
module outer(z0, z1) {
	translate([0, 0, z0]) rr(-o, -o, bw + 2 * o, bd + 2 * o, r_board + o, z1 - z0);
}
module inner(z0, z1, extra = 0) {
	translate([0, 0, z0]) rr(-fit - extra, -fit - extra, bw + 2 * (fit + extra),
	                         bd + 2 * (fit + extra), r_board + fit + extra, z1 - z0);
}

/* the USB-C end: the receptacle through the wall, and a recess so that a
 * plug's overmold (up to 13 x 7 mm) seats on the receptacle's face */
usbc_face = usbc[0][0] + 0.2;                       // the receptacle stands out 0.2 mm
module usbc_cut() {
	translate([-o - 1, usbc[0][1] - fit - 0.1, -0.3])
		cube([o + 1 + 1, usbc[1][1] - usbc[0][1] + 2 * fit + 0.2, usbc_h + 0.55]);
	// the recess for the plug's overmold (USB-C: at most 12.35 x 6.5 mm,
	// around the receptacle's middle); the floor and the wall below it stay
	translate([-o - 1, usbc_yc - plug_w / 2, usbc_zc - plug_h / 2])
		cube([usbc_face + o + 1, plug_w, top_z + 1 - (usbc_zc - plug_h / 2)]);
}
/* the socket end: open above the board's bottom, and around the socket */
module socket_cut() {
	translate([bw - 0.5, -o - 1, -bt + 0.2])
		cube([o + 2, bd + 2 * o + 2, top_z + bt + 1]);
	translate([sock[0][0] - 0.2, sock[0][1] - 0.2, -bt + 0.2])
		cube([sock[1][0] - sock[0][0] + 5, sock[1][1] - sock[0][1] + 0.4,
		      socket_h + 0.2 + bt - 0.2]);
}

/* ---- the tray ---- */
module bottom() {
	difference() {
		union() {
			difference() {
				outer(bot_z, split);
				inner(bot_z + floor_t, split + 1);
				translate([0, 0, split - lip]) inner(0, lip + 1, wall / 2);
			}
			// the bosses the board rests on, around the bolts
			for (h = holes) translate([h[0], h[1], bot_z]) cylinder(d = 7, h = -bt - bot_z);
			// and a rail under the socket end (clear of the socket's leads)
			translate([20.5, 5.5, bot_z]) cube([3.5, 14, -bt - bot_z]);
		}
		usbc_cut();
		socket_cut();
		for (h = holes) {
			translate([h[0], h[1], bot_z - 1]) cylinder(d = bolt_d, h = 20);
			// the nut, from below
			translate([h[0], h[1], bot_z - 1]) rotate(30)
				cylinder(d = (nut_af + 2 * nut_fit) / cos(30), h = nut_depth + 1, $fn = 6);
		}
	}
}

/* ---- the lid ---- */
module lid() {
	difference() {
		union() {
			difference() {
				outer(split, top_z);
				inner(split - 1, ceil_z);
			}
			difference() {
				inner(split - lip + 0.2, split + 0.01, wall / 2 - fit);
				inner(split - lip, split + 1);
			}
			// the bosses that press the board onto the tray's, around the bolts
			for (h = holes) translate([h[0], h[1], 0.05]) cylinder(d = 5.5, h = ceil_z);
			// a rib on the socket (it takes the module's push and pull)
			translate([sock[0][0] + 1, sock[0][1] + 1, socket_h + 0.1])
				cube([sock[1][0] - sock[0][0] - 2.5, sock[1][1] - sock[0][1] - 2, ceil_z - socket_h]);
			if (button == "flexure")
				translate([btn[0], btn[1], btn_h + nub_gap])
					cylinder(d = 1.6, h = ceil_z - btn_h - nub_gap + 0.01);
		}
		usbc_cut();
		socket_cut();
		for (h = holes) {
			translate([h[0], h[1], -1]) cylinder(d = bolt_d, h = 20);
			// the countersink: the head flush with the top
			translate([h[0], h[1], top_z - (head_d - bolt_d) / 2 - 0.05])
				cylinder(d1 = bolt_d, d2 = head_d + 0.1, h = (head_d - bolt_d) / 2 + 0.1);
		}
		translate([led[0], led[1], ceil_z - 1]) cylinder(d = 2.0, h = lid_t + 2);
		if (button == "flexure") {
			// a tab cut free on three sides, hinged towards the middle
			tw = 4.0; tl = 6.0; s = 0.6;
			translate([btn[0] - tw / 2, btn[1] + 1.8 - tl, ceil_z - 0.1])
				difference() {
					cube([tw, tl + s, lid_t + 0.2]);
					translate([s, -1, -1]) cube([tw - 2 * s, tl + 1, lid_t + 3]);
				}
			translate([btn[0], btn[1], top_z + 1.0]) sphere(d = 2.6);
		} else {
			translate([btn[0], btn[1], ceil_z - 1]) cylinder(d = 1.6, h = lid_t + 2);
		}
		// pin 1 of the socket
		translate([sock[1][0] - 2.4, pin1[1], top_z - 0.4])
			linear_extrude(1) polygon([[0, -0.9], [0, 0.9], [1.5, 0]]);
		// the Machdyne "///" and the name
		if (logo) translate([12.5, 14.3, top_z - 0.4]) linear_extrude(1) slashes(7, 4.4);
		if (label != "")
			translate([12.5, 9.2, top_z - 0.4]) linear_extrude(1)
				text(label, size = 1.9, halign = "center", valign = "center",
				     font = "Liberation Sans:style=Bold");
	}
}

/* three slashes, w wide and h tall in all */
module slashes(w, h) {
	sw = w / 4.2;           // one slash's width along x
	lean = h * 0.45;
	for (i = [0:2])
		translate([-w / 2 + i * (w - sw - lean) / 2, -h / 2])
			polygon([[0, 0], [sw * 0.6, 0], [sw * 0.6 + lean, h], [lean, h]]);
}

/* ---- the board, from its footprints (a stand-in for its STEP model) ---- */
module board() {
	color("darkgreen") translate([0, 0, -bt]) difference() {
		rr(0, 0, bw, bd, r_board, bt);
		for (h = holes) translate([h[0], h[1], -1]) cylinder(d = 2.7, h = 4);
	}
	color("silver") translate([usbc[0][0], usbc[0][1], 0])
		cube([usbc[1][0] - usbc[0][0], usbc[1][1] - usbc[0][1], usbc_h]);
	color("black") translate([sock[0][0], sock[0][1], 0])
		cube([sock[1][0] - sock[0][0], sock[1][1] - sock[0][1], socket_h]);
	color("white") translate([btn[0] - 1.5, btn[1] - 2, 0]) cube([3, 4, btn_h]);
	color("white") translate([led[0] - 0.8, led[1] - 0.4, 0]) cube([1.6, 0.8, 0.6]);
	color("black") translate([9.6, 10.9, 0]) cube([3, 3, 0.8]);             // U1
	color("black") translate([3.2, 2.6, 0]) cube([3.1, 3.0, 1.1]);           // U2
	color("gray") for (i = [0:5]) translate([15.9, pin1[1] - 2.54 * i, -bt - 1.7])
		cylinder(d = 0.6, h = 1.7);
	color("gray") for (p = [[1.65, 16.6], [1.65, 7.95], [5.83, 7.95]])
		translate([p[0], p[1], -bt - 1.0]) cylinder(d = 1.0, h = 1.0);
}

module the_board() {
	if (board_model) color("seagreen") import("schnecke-board.stl"); else board();
}

module bolts() {
	color("silver") for (h = holes) translate([h[0], h[1], top_z - bolt_len]) {
		cylinder(d = 2.5, h = bolt_len);
		translate([0, 0, bolt_len - 1.5]) cylinder(d1 = 2.5, d2 = 4.7, h = 1.5);
	}
	color("silver") for (h = holes) translate([h[0], h[1], bot_z + 0.4]) rotate(30)
		difference() {
			cylinder(d = nut_af / cos(30), h = nut_h, $fn = 6);
			translate([0, 0, -1]) cylinder(d = 2.5, h = 4);
		}
}

if (part == "bottom") translate([0, 0, -bot_z]) bottom();
else if (part == "lid") translate([0, bd, top_z]) rotate([180, 0, 0]) lid();
else if (part == "both") {
	translate([0, 0, -bot_z]) bottom();
	translate([0, 2 * bd + 2 * o + 6, top_z]) rotate([180, 0, 0]) lid();
} else if (part == "assembly") {
	color("gold") bottom(); the_board(); bolts(); color("gold", 0.45) lid();
} else if (part == "exploded") {
	color("gold") bottom(); the_board();
	translate([0, 0, 10]) { bolts(); color("gold") lid(); }
} else if (part == "section") {
	intersection() {
		union() { color("gold") bottom(); the_board(); bolts(); color("gold") lid(); }
		translate([-30, section_y, -20]) cube([80, 40, 40]);
	}
} else if (part == "bottom_asm") bottom();
else if (part == "lid_asm") lid();
else if (part == "board") board();
