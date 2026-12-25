"""Parametric, 100% support-free B-Rep CAD builders for the Companion C3 Scale."""

from __future__ import annotations

import math
from build123d import (
    Align,
    Axis,
    Box,
    Compound,
    Cone,
    Cylinder,
    extrude,
    fillet,
    Location,
    Mode,
    Part,
    Plane,
    RectangleRounded,
    Rot,
    SlotOverall,
    Solid,
    Text,
    loft,
)

from params import ScaleParams


# ---------------------------------------------------------------------------
# Geometry helpers
# ---------------------------------------------------------------------------

def _rounded_prism(
    cx: float,
    cy: float,
    z0: float,
    sx: float,
    sy: float,
    sz: float,
    r: float,
) -> Part:
    """Create a Z-extruded rounded rectangle prism on [z0, z0 + sz]."""
    sk = Plane.XY.offset(z0) * RectangleRounded(sx, sy, r)
    part = extrude(sk, amount=sz)
    return Location((cx, cy, 0.0)) * part


def _box_at(cx: float, cy: float, z0: float, sx: float, sy: float, sz: float) -> Part:
    return Location((cx, cy, z0)) * Box(sx, sy, sz, align=(Align.CENTER, Align.CENTER, Align.MIN))


def _pill_cutout_x(
    x0: float, x1: float, cy: float, cz: float, w_y: float, h_z: float, vertical: bool = False
) -> Part:
    """Stadium (pill) slot punching along X from x0 to x1."""
    if vertical:
        sk = Plane.YZ.offset(x0) * Location((cy, cz)) * Rot(0, 0, 90) * SlotOverall(h_z, w_y)
    else:
        sk = Plane.YZ.offset(x0) * Location((cy, cz)) * SlotOverall(w_y, h_z)
    return extrude(sk, amount=(x1 - x0))


def _support_free_cb_up(
    cx: float,
    cy: float,
    z_bottom: float,
    z_top: float,
    cb_d: float,
    cb_depth: float,
    thru_d: float,
) -> Part:
    """Counterbore opening from z_bottom upward with a 45° support-free cone transition.

    Used when printing bottom-down (Z=0 on bed) and screws enter from underneath.
    """
    cb_r = cb_d * 0.5
    thru_r = thru_d * 0.5
    cone_h = max(0.2, cb_r - thru_r)
    cb = Location((cx, cy, z_bottom)) * Cylinder(cb_r, cb_depth, align=(Align.CENTER, Align.CENTER, Align.MIN))
    cone = Location((cx, cy, z_bottom + cb_depth)) * Cone(
        cb_r, thru_r, cone_h, align=(Align.CENTER, Align.CENTER, Align.MIN)
    )
    thru_start = z_bottom + cb_depth + cone_h
    thru_h = max(0.2, z_top - thru_start)
    thru = Location((cx, cy, thru_start)) * Cylinder(thru_r, thru_h, align=(Align.CENTER, Align.CENTER, Align.MIN))
    return cb + cone + thru


def _support_free_cb_down(
    cx: float,
    cy: float,
    z_top: float,
    z_bottom: float,
    cb_d: float,
    cb_depth: float,
    thru_d: float,
) -> Part:
    """Counterbore opening from z_top downward with a 45° support-free cone (for top-down prints).

    When the part is flipped top-face-down for printing, the cone narrows upward at 45°.
    """
    cb_r = cb_d * 0.5
    thru_r = thru_d * 0.5
    cone_h = max(0.2, cb_r - thru_r)
    cb = Location((cx, cy, z_top - cb_depth)) * Cylinder(
        cb_r, cb_depth, align=(Align.CENTER, Align.CENTER, Align.MIN)
    )
    cone = Location((cx, cy, z_top - cb_depth - cone_h)) * Cone(
        thru_r, cb_r, cone_h, align=(Align.CENTER, Align.CENTER, Align.MIN)
    )
    thru_end = z_top - cb_depth - cone_h
    thru_h = max(0.2, thru_end - z_bottom)
    thru = Location((cx, cy, z_bottom)) * Cylinder(thru_r, thru_h, align=(Align.CENTER, Align.CENTER, Align.MIN))
    return cb + cone + thru


def _boss_with_pilot(
    cx: float,
    cy: float,
    z0: float,
    z1: float,
    od: float,
    pilot_d: float,
    pilot_depth: float,
    from_top: bool = True,
) -> tuple[Part, Part]:
    """Return (solid_boss, pilot_hole_cutout)."""
    h = z1 - z0
    boss = Location((cx, cy, z0)) * Cylinder(od * 0.5, h, align=(Align.CENTER, Align.CENTER, Align.MIN))
    if from_top:
        hole = Location((cx, cy, z1 - pilot_depth)) * Cylinder(
            pilot_d * 0.5, pilot_depth + 0.1, align=(Align.CENTER, Align.CENTER, Align.MIN)
        )
    else:
        hole = Location((cx, cy, z0 - 0.1)) * Cylinder(
            pilot_d * 0.5, pilot_depth + 0.1, align=(Align.CENTER, Align.CENTER, Align.MIN)
        )
    return boss, hole


def _chamfered_outer_recess_x(
    x_outer: float,
    depth: float,
    cy: float,
    cz: float,
    w_y: float,
    h_z: float,
) -> Part:
    """Create a 45°-chamfered rectangular pocket cutting inward from x_outer."""
    sk_outer = Plane.YZ.offset(x_outer + 0.05) * Location((cy, cz)) * RectangleRounded(w_y, h_z, 0.8)
    sk_inner = (
        Plane.YZ.offset(x_outer - depth)
        * Location((cy, cz))
        * RectangleRounded(w_y - 2.0 * depth, h_z - 2.0 * depth, 0.4)
    )
    return loft([sk_outer, sk_inner])


def _pill_chamfer_x(
    x_outer: float, depth: float, cy: float, cz: float, w_y: float, h_z: float, vertical: bool = False
) -> Part:
    """Create a 45°-chamfered outer funnel for a pill cutout cutting inward from x_outer."""
    if vertical:
        sk_out = (
            Plane.YZ.offset(x_outer + 0.05)
            * Location((cy, cz))
            * Rot(0, 0, 90)
            * SlotOverall(h_z + 2.0 * depth, w_y + 2.0 * depth)
        )
        sk_in = (
            Plane.YZ.offset(x_outer - depth)
            * Location((cy, cz))
            * Rot(0, 0, 90)
            * SlotOverall(h_z, w_y)
        )
    else:
        sk_out = (
            Plane.YZ.offset(x_outer + 0.05)
            * Location((cy, cz))
            * SlotOverall(w_y + 2.0 * depth, h_z + 2.0 * depth)
        )
        sk_in = Plane.YZ.offset(x_outer - depth) * Location((cy, cz)) * SlotOverall(w_y, h_z)
    return loft([sk_out, sk_in])


def _place_on_bed(part: Part) -> Part:
    """Flip 180° around X, center XY around origin, and shift Z_min to 0 for printing."""
    flipped = Rot(180, 0, 0) * part
    bb = flipped.bounding_box()
    cx = (bb.min.X + bb.max.X) * 0.5
    cy = (bb.min.Y + bb.max.Y) * 0.5
    return Location((-cx, -cy, -bb.min.Z)) * flipped


# ---------------------------------------------------------------------------
# 1. Base Chassis
# ---------------------------------------------------------------------------

def build_base_chassis(p: ScaleParams) -> Part:
    """Build the lower chassis (prints bottom-down, 0 supports)."""
    cy_mid = p.depth * 0.5
    inner_w = p.width - 2.0 * p.wall_thickness
    inner_d = p.depth - 2.0 * p.wall_thickness
    inner_r = max(2.0, p.corner_radius - p.wall_thickness)

    # 1. Outer body up to weighing-bay wall height (25.5 mm) + hollow cavity
    outer_low = _rounded_prism(0.0, cy_mid, 0.0, p.width, p.depth, p.chassis_weighing_wall_z, p.corner_radius)
    cavity_low = _rounded_prism(
        0.0,
        cy_mid,
        p.floor_thickness,
        inner_w,
        inner_d,
        p.chassis_weighing_wall_z - p.floor_thickness + 0.5,
        inner_r,
    )
    chassis = outer_low - cavity_low

    # 2. Front bezel bay upper walls (Y = 0 .. bezel_depth, Z = 25.5 .. 29.0)
    # Build rounded front block up to 29.0, clip to Y <= bezel_depth, subtract front inner cavity
    front_outer = _rounded_prism(
        0.0, cy_mid, p.chassis_weighing_wall_z - 0.1, p.width, p.depth, p.bezel_top_z - 2.0 - p.chassis_weighing_wall_z + 0.1, p.corner_radius
    )
    front_clip = _box_at(0.0, p.bezel_depth * 0.5, p.chassis_weighing_wall_z - 0.2, p.width + 2.0, p.bezel_depth, 6.0)
    front_wall_ring = (front_outer & front_clip) - _rounded_prism(
        0.0,
        cy_mid,
        p.chassis_weighing_wall_z - 0.2,
        inner_w,
        inner_d,
        6.0,
        inner_r,
    )
    chassis = chassis + front_wall_ring

    # 3. Inner splash-dam lip around the weighing bay (Y = pan_y_min + 1.3 .. depth - 2.8)
    # Outer face of dam is inset by (pan_skirt_thickness + splash_dam_radial_gap) = 2.8 mm from outer shell
    dam_inset = p.pan_skirt_thickness + p.splash_dam_radial_gap
    dam_outer_w = p.width - 2.0 * dam_inset
    dam_outer_d = p.depth - 2.0 * dam_inset
    dam_inner_w = dam_outer_w - 2.0 * p.splash_dam_thickness
    dam_inner_d = dam_outer_d - 2.0 * p.splash_dam_thickness
    dam_outer_r = max(2.0, p.corner_radius - dam_inset)
    dam_inner_r = max(1.0, dam_outer_r - p.splash_dam_thickness)

    dam_ring = _rounded_prism(
        0.0,
        cy_mid,
        p.chassis_weighing_wall_z - 0.5,
        dam_outer_w,
        dam_outer_d,
        p.splash_dam_top_z - p.chassis_weighing_wall_z + 0.5,
        dam_outer_r,
    ) - _rounded_prism(
        0.0,
        cy_mid,
        p.chassis_weighing_wall_z - 0.6,
        dam_inner_w,
        dam_inner_d,
        p.splash_dam_top_z - p.chassis_weighing_wall_z + 1.0,
        dam_inner_r,
    )
    # Trim dam to weighing bay rear of bezel (plus short side overlap at Y = bezel_depth)
    dam_y_start = p.pan_y_min + 2.6
    dam_clip = _box_at(
        0.0,
        (dam_y_start + p.depth) * 0.5,
        p.chassis_weighing_wall_z - 0.6,
        p.width,
        p.depth - dam_y_start + 1.0,
        p.splash_dam_top_z - p.chassis_weighing_wall_z + 1.0,
    )
    # Also add a horizontal shelf bridging outer wall to splash dam at Z = 24.5..25.5 so dam is solidly anchored
    dam_shelf = (
        _rounded_prism(0.0, cy_mid, p.chassis_weighing_wall_z - 1.2, inner_w + 0.5, inner_d + 0.5, 1.2, inner_r)
        - _rounded_prism(0.0, cy_mid, p.chassis_weighing_wall_z - 1.3, dam_inner_w, dam_inner_d, 1.4, dam_inner_r)
    ) & _box_at(
        0.0,
        (dam_y_start + p.depth) * 0.5,
        p.chassis_weighing_wall_z - 1.3,
        p.width,
        p.depth - dam_y_start + 1.0,
        1.5,
    )
    # 45° chamfer under the shelf so it prints 100% support-free
    dam_shelf_chamfer = (
        _rounded_prism(0.0, cy_mid, p.chassis_weighing_wall_z - 2.8, inner_w + 0.5, inner_d + 0.5, 1.6, inner_r)
        - _rounded_prism(0.0, cy_mid, p.chassis_weighing_wall_z - 2.9, inner_w - 2.2, inner_d - 2.2, 1.8, max(1.0, inner_r - 1.1))
    ) & _box_at(
        0.0,
        (dam_y_start + p.depth) * 0.5,
        p.chassis_weighing_wall_z - 2.9,
        p.width,
        p.depth - dam_y_start + 1.0,
        1.9,
    )
    chassis = chassis + (dam_ring & dam_clip) + dam_shelf + dam_shelf_chamfer

    additions: list[Part] = []
    subtractions: list[Part] = []

    # 4. Two Front Bezel M3x12 Mounting Columns (X = ±41.0, Y = bezel_mount_y)
    for sx in (-1, 1):
        bx = sx * p.bezel_mount_x
        by = p.bezel_mount_y
        col = Location((bx, by, p.floor_thickness - 0.1)) * Cylinder(
            p.m3_boss_od * 0.5,
            p.bezel_base_col_top_z - p.floor_thickness + 0.1,
            align=(Align.CENTER, Align.CENTER, Align.MIN),
        )
        # Gusset connecting column to adjacent outer wall
        gusset_x = bx + sx * 2.5
        gusset = _box_at(gusset_x, by, p.floor_thickness - 0.1, 5.0, 4.0, 8.0)
        additions.extend([col, gusset])
        subtractions.append(
            _support_free_cb_up(
                bx,
                by,
                0.0,
                p.bezel_base_col_top_z + 0.1,
                p.m3_head_cb_d,
                p.bezel_cb_depth_z,
                p.m3_clearance_d,
            )
        )

    # 5. 1kg Load Cell Fixed-End Mounting Boss (+X side, X = +14.0 .. +40.5, Y = p.lc_y)
    boss_cx = (p.lc_boss_x_min + p.lc_boss_x_max) * 0.5
    boss_len = p.lc_boss_x_max - p.lc_boss_x_min
    lc_boss = _box_at(boss_cx, p.lc_y, p.floor_thickness - 0.1, boss_len, p.lc_boss_width, p.lc_mount_z - p.floor_thickness + 0.1)
    # Alignment lips along front/back of fixed end only (X = 16..40), 1.5 mm tall
    for sy in (-1, 1):
        additions.append(
            _box_at(
                28.0,
                p.lc_y + sy * (p.lc_width * 0.5 + 0.9),
                p.lc_mount_z - 0.1,
                23.0,
                1.4,
                1.6,
            )
        )
    # Floor stiffening ribs radiating along X & Y from fixed boss (kept <= 1.2 mm above floor so moving end has >2.2 mm gap)
    additions.append(_box_at(27.2, p.lc_y, p.floor_thickness - 0.1, 32.0, 2.4, 1.3))
    additions.append(_box_at(p.lc_boss_x_max - 2.0, p.lc_y, p.floor_thickness - 0.1, 4.0, 20.0, 1.6))
    additions.append(lc_boss)

    for hx in p.lc_fixed_hole_xs:
        subtractions.append(
            _support_free_cb_up(
                hx,
                p.lc_y,
                0.0,
                p.lc_mount_z + 0.1,
                p.m5_head_cb_d,
                2.0,
                p.m5_clearance_d,
            )
        )

    # 6. Rotated-90° Vertical 18650 Battery Module Mounting
    # 6a. Floor locating slot (0.6 mm deep into 2.2 mm floor -> Z = 1.6 .. 2.2)
    subtractions.append(
        _box_at(
            p.bat_x_offset,
            p.bat_y,
            p.bat_pcb_z_min - 0.05,
            p.bat_pcb_l + 1.0,
            p.bat_pcb_t + 0.6,
            p.floor_thickness - p.bat_pcb_z_min + 0.15,
        )
    )
    # 6b. Left post behind bare -X PCB end (+Y) & Right post in front of bare +X PCB end (-Y)
    # Clears both the -Y caps/load cell and the +Y asymmetric 18650 holder!
    bat_posts = [
        (p.bat_post_left_x, +1.0),   # (-41.5, +Y rearward)
        (p.bat_post_right_x, -1.0),  # (+42.0, -Y forward)
    ]
    for px, sy_dir in bat_posts:
        # Guide rib gripping the bare FR4 end on the post side
        additions.append(
            _box_at(
                px,
                p.bat_y + sy_dir * (p.bat_pcb_t * 0.5 + 0.85),
                p.floor_thickness - 0.1,
                4.8,
                1.2,
                16.0,
            )
        )
        # Opposite side short locating lip on left end (clears -Y USB-C)
        if px < 0:
            additions.append(
                _box_at(
                    px + 2.0,
                    p.bat_y - (p.bat_pcb_t * 0.5 + 0.85),
                    p.floor_thickness - 0.1,
                    4.0,
                    1.2,
                    5.0,
                )
            )
        boss, hole = _boss_with_pilot(
            px,
            p.bat_y + sy_dir * p.bat_post_y_off,
            p.floor_thickness - 0.1,
            p.bat_post_top_z,
            p.bat_post_od,
            p.m3_pilot_d,
            11.0,
            from_top=True,
        )
        additions.append(boss)
        additions.append(
            _box_at(
                px,
                p.bat_y + sy_dir * (p.bat_post_y_off * 0.55),
                p.floor_thickness - 0.1,
                2.4,
                p.bat_post_y_off - 1.0,
                14.0,
            )
        )
        subtractions.append(hole)

    # Vertical Battery Charging USB-C Cutout on Left Wall (-X) aligned to -Y component face
    subtractions.append(
        _pill_cutout_x(
            -p.width * 0.5 - 0.2,
            -p.inner_x_half + 0.2,
            p.bat_usbc_y,
            p.bat_usbc_cut_z,
            p.bat_usbc_cut_w,
            p.bat_usbc_cut_h,
            vertical=True,
        )
    )
    subtractions.append(
        _pill_chamfer_x(
            -p.width * 0.5,
            1.0,
            p.bat_usbc_y,
            p.bat_usbc_cut_z,
            p.bat_usbc_cut_w,
            p.bat_usbc_cut_h,
            vertical=True,
        )
    )

    # 7. ESP32-C3 SuperMini Cradle (left front-mid bay)
    c3_cx = p.c3_x_min + p.c3_l * 0.5
    c3_pocket_l = p.c3_l + 2.0 * p.pcb_xy_clearance
    c3_pocket_w = p.c3_w + 2.0 * p.pcb_xy_clearance
    # Perimeter rail frame (2.0 mm high -> Z = 4.6) + side retention lip (1.2 mm high)
    c3_rail = _box_at(c3_cx, p.c3_y, p.floor_thickness - 0.1, c3_pocket_l + 2.4, c3_pocket_w + 2.4, p.c3_rail_z - p.floor_thickness + 0.1) - _box_at(
        c3_cx, p.c3_y, p.floor_thickness + 0.4, c3_pocket_l - 2.4, c3_pocket_w - 2.4, p.c3_rail_z
    )
    # Locator wall around +X and ±Y (leaves -X open for USB-C)
    c3_wall = _box_at(c3_cx + 0.6, p.c3_y, p.c3_rail_z - 0.1, c3_pocket_l + 1.2, c3_pocket_w + 2.4, 1.5) - _box_at(
        c3_cx - 0.2, p.c3_y, p.c3_rail_z - 0.2, c3_pocket_l + 0.5, c3_pocket_w, 2.0
    )
    additions.extend([c3_rail, c3_wall])

    for sy in (-1, 1):
        boss, hole = _boss_with_pilot(
            c3_cx,
            p.c3_y + sy * (c3_pocket_w * 0.5 + 2.4),
            p.floor_thickness - 0.1,
            p.c3_rail_z + 2.0,
            p.m17_boss_od,
            p.m17_pilot_d,
            5.0,
            from_top=True,
        )
        additions.append(boss)
        subtractions.append(hole)

    if p.expose_c3_usbc:
        subtractions.append(
            _pill_cutout_x(
                -p.width * 0.5 - 0.2,
                -p.inner_x_half + 0.2,
                p.c3_y,
                p.c3_usbc_cut_z,
                p.c3_usbc_cut_w,
                p.c3_usbc_cut_h,
            )
        )

    # 8. HX711 ADC Cradle
    hx_cx = p.hx_x_min + p.hx_l * 0.5
    hx_pocket_l = p.hx_l + 2.0 * p.pcb_xy_clearance
    hx_pocket_w = p.hx_w + 2.0 * p.pcb_xy_clearance
    hx_rail = _box_at(hx_cx, p.hx_y, p.floor_thickness - 0.1, hx_pocket_l + 2.4, hx_pocket_w + 2.4, p.hx_rail_z - p.floor_thickness + 0.1) - _box_at(
        hx_cx, p.hx_y, p.floor_thickness + 0.4, hx_pocket_l - 2.4, hx_pocket_w - 2.4, p.hx_rail_z
    )
    hx_wall = _box_at(hx_cx, p.hx_y, p.hx_rail_z - 0.1, hx_pocket_l + 2.4, hx_pocket_w + 2.4, 1.5) - _box_at(
        hx_cx, p.hx_y, p.hx_rail_z - 0.2, hx_pocket_l, hx_pocket_w, 2.0
    )
    additions.extend([hx_rail, hx_wall])

    for sy in (-1, 1):
        boss, hole = _boss_with_pilot(
            hx_cx,
            p.hx_y + sy * (hx_pocket_w * 0.5 + 2.4),
            p.floor_thickness - 0.1,
            p.hx_rail_z + 2.0,
            p.m17_boss_od,
            p.m17_pilot_d,
            5.0,
            from_top=True,
        )
        additions.append(boss)
        subtractions.append(hole)

    # 9. Power Switch (SUNGMUN-21) Pocket on Right Wall (+X) with shoulder sweep & solid retaining wall
    sw_z0 = p.sw_center_z - p.sw_body_h * 0.5
    # Inner blue-body recess (48.8 -> 49.2, 11.4 x 3.0 mm)
    subtractions.append(
        _box_at(
            (p.inner_x_half + p.sw_wall_thin_x) * 0.5 - 0.1,
            p.sw_y,
            sw_z0,
            p.sw_wall_thin_x - p.inner_x_half + 0.2,
            p.sw_body_l + 0.3,
            p.sw_body_h,
        )
    )
    # 0.8 mm red-slider shoulder sweep pocket (49.2 -> 50.0, 11.4 x 2.9 mm)
    subtractions.append(
        _box_at(
            p.sw_wall_thin_x + p.sw_shoulder_depth * 0.5 - 0.05,
            p.sw_y,
            p.sw_center_z - 1.45,
            p.sw_shoulder_depth + 0.1,
            p.sw_body_l + 0.3,
            2.9,
        )
    )
    # Tight 5.2 x 2.2 mm thumb-knob slot through remaining solid wall (50.0 .. 51.0)
    subtractions.append(
        _box_at(
            (p.sw_wall_thin_x + p.sw_shoulder_depth + p.width * 0.5) * 0.5,
            p.sw_y,
            p.sw_center_z - p.sw_slot_h * 0.5,
            2.4,
            p.sw_slot_w,
            p.sw_slot_h,
        )
    )
    # Outer 45° chamfered finger-access recess (0.5 mm deep: 50.5 .. 51.0)
    subtractions.append(
        _chamfered_outer_recess_x(
            p.width * 0.5,
            p.sw_recess_depth,
            p.sw_y,
            p.sw_center_z,
            p.sw_recess_w,
            p.sw_recess_h,
        )
    )
    # Support-free 45° sloped shelf under 2.8 mm switch body (0.05 mm below sw_z0 avoids coplanar face)
    shelf_top_cx = p.sw_wall_thin_x - p.sw_body_d * 0.5 + 0.3
    shelf_bot_cx = p.sw_wall_thin_x - 1.2
    sk_shelf_top = Plane.XY.offset(sw_z0 - 0.05) * Location((shelf_top_cx, p.sw_y)) * RectangleRounded(3.8, p.sw_body_l + 2.4, 0.4)
    sk_shelf_bot = Plane.XY.offset(sw_z0 - 3.05) * Location((shelf_bot_cx, p.sw_y)) * RectangleRounded(0.8, p.sw_body_l + 2.4, 0.2)
    sw_shelf = loft([sk_shelf_bot, sk_shelf_top])
    # Tight side guide rails for switch body (±Y, leaving 11.4 mm slot; top 0.1 mm below retainer)
    sw_guides = []
    for sy in (-1, 1):
        sw_guides.append(
            _box_at(p.sw_wall_thin_x - p.sw_body_d * 0.5 - 0.1, p.sw_y + sy * (p.sw_body_l * 0.5 + 0.8), sw_z0 - 0.2, 4.8, 1.3, p.sw_body_h + 0.1)
        )
    additions.extend([sw_shelf] + sw_guides)

    # Two M1.7x6 bosses flanking switch backstop (clear of downward pins at Y = ±2.54)
    sw_boss_x = p.sw_wall_thin_x - p.sw_body_d - 2.6
    for sy in (-1, 1):
        boss, hole = _boss_with_pilot(
            sw_boss_x,
            p.sw_y + sy * 7.8,
            p.floor_thickness - 0.1,
            p.sw_center_z + p.sw_body_h * 0.5,
            p.m17_boss_od,
            p.m17_pilot_d,
            5.0,
            from_top=True,
        )
        additions.append(boss)
        subtractions.append(hole)

    # 10. Optional debossed port labels on base underside (0.3 mm deep, prints cleanly on bed)
    if p.include_port_labels:
        pl = Plane.XY.offset(0.0)
        # Mirror text on Z=0 so it reads normally when looking at the underside
        chg_txt = (
            pl
            * Location((-p.width * 0.5 + 5.5, p.bat_usbc_y))
            * Rot(0, 180, -90)
            * Text("CHG", font_size=4.0)
        )
        subtractions.append(extrude(chg_txt, amount=0.35))
        if p.expose_c3_usbc:
            mcu_txt = (
                pl
                * Location((-p.width * 0.5 + 5.5, p.c3_y))
                * Rot(0, 180, -90)
                * Text("MCU", font_size=4.0)
            )
            subtractions.append(extrude(mcu_txt, amount=0.35))

    result = chassis + Compound(children=additions) - Compound(children=subtractions)
    result.label = "BaseChassis"
    return result


# ---------------------------------------------------------------------------
# 2. Front Bezel (OLED + Touch)
# ---------------------------------------------------------------------------

def build_front_bezel_asm(p: ScaleParams) -> Part:
    """Build front bezel in assembly coordinates (prints top-face-down via build_front_bezel)."""
    cy_mid = p.depth * 0.5
    plate_z0 = p.bezel_top_z - p.bezel_roof_thickness  # 28.5
    seam_z = p.bezel_top_z - 2.0                       # 29.0 (meets base front wall top)

    # Top plate matches front bay outer footprint (Y = 0 .. bezel_depth)
    outer_plate = _rounded_prism(0.0, cy_mid, seam_z, p.width, p.depth, p.bezel_top_z - seam_z, p.corner_radius)
    front_clip = _box_at(0.0, p.bezel_depth * 0.5, seam_z - 0.1, p.width + 2.0, p.bezel_depth, 4.0)
    bezel = outer_plate & front_clip

    # Crisp 0.5 mm chamfer along top outer edge
    top_edges = bezel.edges().filter_by(lambda e: abs(e.center().Z - p.bezel_top_z) < 0.05)
    try:
        bezel = fillet(top_edges, radius=0.5)
    except Exception:
        pass

    # Inner alignment skirt lip inside base walls (Z = 27.0 .. 29.0)
    inner_w = p.width - 2.0 * p.wall_thickness - 0.5
    inner_d = p.depth - 2.0 * p.wall_thickness - 0.5
    inner_r = max(1.5, p.corner_radius - p.wall_thickness - 0.25)
    skirt_outer = _rounded_prism(0.0, cy_mid, seam_z - 1.8, inner_w, inner_d, 1.9, inner_r)
    skirt_inner = _rounded_prism(0.0, cy_mid, seam_z - 1.9, inner_w - 2.6, inner_d - 2.6, 2.2, max(1.0, inner_r - 1.3))
    skirt_ring = (skirt_outer - skirt_inner) & _box_at(0.0, p.bezel_depth * 0.5, seam_z - 2.0, p.width, p.bezel_depth, 2.5)
    # Keep front skirt clear of OLED/Touch pocket area (only keep left/right ends + rear corners)
    skirt_clear = _box_at(0.0, p.bezel_depth * 0.5, seam_z - 2.1, 80.0, p.bezel_depth - 2.0, 2.6)
    bezel = bezel + (skirt_ring - skirt_clear)

    additions: list[Part] = []
    subtractions: list[Part] = []

    # 2x M3 mounting bosses (X = ±41.0, Y = bezel_mount_y, extending down to Z = 18.2)
    for sx in (-1, 1):
        boss, hole = _boss_with_pilot(
            sx * p.bezel_mount_x,
            p.bezel_mount_y,
            p.bezel_base_col_top_z + 0.2,
            seam_z + 0.1,
            8.0,
            p.m3_pilot_d,
            10.0,
            from_top=False,
        )
        additions.append(boss)
        subtractions.append(hole)

    # 0.91" OLED Pocket & Beveled Viewing Window
    oled_y0 = p.oled_y_min + p.oled_y_shift
    oled_cy = oled_y0 + p.oled_pcb_w * 0.5
    oled_cx = p.oled_x_min + p.oled_pcb_l * 0.5
    # Recess pocket from underside up to glass seat (Z = 30.0)
    oled_pocket = _box_at(
        oled_cx,
        oled_cy,
        seam_z - 0.1,
        p.oled_pcb_l + 2.0 * p.pcb_xy_clearance,
        p.oled_pcb_w + 2.0 * p.pcb_xy_clearance,
        p.oled_glass_seat_z - seam_z + 0.1,
    )
    subtractions.append(oled_pocket)

    # Active display opening centered on exact active pixels (+ 0.8 mm per side margin)
    win_x0 = p.oled_x_min + p.oled_active_x_off - p.oled_window_margin
    win_w = p.oled_active_w + 2.0 * p.oled_window_margin
    win_y1 = oled_y0 + p.oled_pcb_w - p.oled_active_y_from_top + p.oled_window_margin
    win_h = p.oled_active_h + 2.0 * p.oled_window_margin
    win_cx = win_x0 + win_w * 0.5
    win_cy = win_y1 - win_h * 0.5

    # 45° outward bevel from Z = 30.0 up to Z = 31.0 (support-free when printed top-face-down!)
    bevel_h = p.bezel_top_z - p.oled_glass_seat_z  # 1.0 mm
    sk_win_bot = Plane.XY.offset(p.oled_glass_seat_z - 0.05) * Location((win_cx, win_cy)) * RectangleRounded(win_w, win_h, 0.6)
    sk_win_top = (
        Plane.XY.offset(p.bezel_top_z + 0.05)
        * Location((win_cx, win_cy))
        * RectangleRounded(win_w + 2.0 * bevel_h, win_h + 2.0 * bevel_h, 1.0)
    )
    subtractions.append(loft([sk_win_bot, sk_win_top]))

    # OLED perimeter retention lip + 2x M1.7x6 bosses
    # Front lip (Y = oled_y0 - 1.5 .. oled_y0 - 0.25)
    additions.append(_box_at(oled_cx, oled_y0 - 0.95, p.oled_glass_seat_z - 2.6, 26.0, 1.3, 2.6))
    for bx in (-25.0, -6.0):
        boss, hole = _boss_with_pilot(
            bx,
            oled_y0 + p.oled_pcb_w + 2.6,
            p.oled_glass_seat_z - 5.5,
            seam_z + 0.1,
            p.m17_boss_od,
            p.m17_pilot_d,
            5.2,
            from_top=False,
        )
        additions.append(boss)
        subtractions.append(hole)

    # Touch Module Pocket + 0.8 mm Sensing Membrane + Top Touch Ring
    z_mem_bot = p.bezel_top_z - p.touch_membrane_t  # 30.2
    if p.touch_option == "hw763":
        tcx, tcy = p.hw763_x_center, p.hw763_y_center
        tl, tw = p.hw763_l, p.hw763_w
        boss_offsets = [(-tl * 0.5 - 2.9, 0.0), (tl * 0.5 + 2.9, 0.0)]
    else:
        tcx, tcy = p.blue_x_center, p.blue_y_center
        tl, tw = p.blue_l, p.blue_w
        boss_offsets = [(-tl * 0.5 - 2.9, 0.0), (tl * 0.5 + 2.9, 0.0)]

    # Pocket from seam_z up to z_mem_bot
    subtractions.append(
        _box_at(
            tcx,
            tcy,
            seam_z - 0.1,
            tl + 2.0 * p.pcb_xy_clearance,
            tw + 2.0 * p.pcb_xy_clearance,
            z_mem_bot - seam_z + 0.1,
        )
    )
    # Retention walls around touch module (leaving Y edges open for wires)
    for dx_b, dy_b in boss_offsets:
        boss, hole = _boss_with_pilot(
            tcx + dx_b,
            tcy + dy_b,
            z_mem_bot - 5.5,
            seam_z + 0.1,
            p.m17_boss_od,
            p.m17_pilot_d,
            5.2,
            from_top=False,
        )
        additions.append(boss)
        subtractions.append(hole)

    # Subtle 0.25 mm debossed ring on top face centered over touch pad
    ring_outer = Location((tcx, tcy, p.bezel_top_z - 0.25)) * Cylinder(5.0, 0.3, align=(Align.CENTER, Align.CENTER, Align.MIN))
    ring_inner = Location((tcx, tcy, p.bezel_top_z - 0.30)) * Cylinder(4.1, 0.4, align=(Align.CENTER, Align.CENTER, Align.MIN))
    subtractions.append(ring_outer - ring_inner)

    result = bezel + Compound(children=additions) - Compound(children=subtractions)
    result.label = "FrontBezel"
    return result


def build_front_bezel(p: ScaleParams) -> Part:
    """Return front bezel oriented flat top-face-down on Z=0 for support-free printing."""
    part = _place_on_bed(build_front_bezel_asm(p))
    part.label = "FrontBezel_Print"
    return part


# ---------------------------------------------------------------------------
# 3. Weighing Pan
# ---------------------------------------------------------------------------

def build_weighing_pan_asm(p: ScaleParams) -> Part:
    """Build floating weighing pan in assembly coordinates (prints top-face-down via build_weighing_pan)."""
    pan_d = p.pan_y_max - p.pan_y_min  # 77.0 mm
    pan_cy = (p.pan_y_min + p.pan_y_max) * 0.5
    plate_z0 = p.pan_top_z - p.pan_thickness  # 30.0 mm

    # 1. Top plate matching rear corner radius (8.0 mm) and gentler front corner radius (3.0 mm)
    # Build rear half with R=8.0, front half with R=3.0, and fuse cleanly
    plate_rear = _rounded_prism(0.0, pan_cy, plate_z0, p.width, pan_d, p.pan_thickness, p.corner_radius)
    plate_front = _rounded_prism(0.0, pan_cy, plate_z0, p.width, pan_d, p.pan_thickness, p.pan_front_corner_r)
    rear_mask = _box_at(0.0, p.pan_y_max - pan_d * 0.25, plate_z0 - 0.1, p.width + 2.0, pan_d * 0.5 + 1.0, p.pan_thickness + 0.2)
    front_mask = _box_at(0.0, p.pan_y_min + pan_d * 0.25, plate_z0 - 0.1, p.width + 2.0, pan_d * 0.5 + 1.0, p.pan_thickness + 0.2)
    plate = (plate_rear & rear_mask) + (plate_front & front_mask)

    # Crisp 0.5 mm fillet on top outer edge
    top_edges = plate.edges().filter_by(lambda e: abs(e.center().Z - p.pan_top_z) < 0.05)
    try:
        plate = fillet(top_edges, radius=0.5)
    except Exception:
        pass

    # 2. Downward drip-skirt (1.6 mm thick down to Z = 27.0 mm)
    skirt_h = plate_z0 - p.pan_skirt_bottom_z + 0.1
    sk_rear_out = _rounded_prism(0.0, pan_cy, p.pan_skirt_bottom_z, p.width, pan_d, skirt_h, p.corner_radius)
    sk_front_out = _rounded_prism(0.0, pan_cy, p.pan_skirt_bottom_z, p.width, pan_d, skirt_h, p.pan_front_corner_r)
    sk_out = (sk_rear_out & _box_at(0.0, p.pan_y_max - pan_d * 0.25, p.pan_skirt_bottom_z - 0.1, p.width + 2.0, pan_d * 0.5 + 1.0, skirt_h + 0.2)) + (
        sk_front_out & _box_at(0.0, p.pan_y_min + pan_d * 0.25, p.pan_skirt_bottom_z - 0.1, p.width + 2.0, pan_d * 0.5 + 1.0, skirt_h + 0.2)
    )
    in_w = p.width - 2.0 * p.pan_skirt_thickness
    in_d = pan_d - 2.0 * p.pan_skirt_thickness
    sk_rear_in = _rounded_prism(0.0, pan_cy, p.pan_skirt_bottom_z - 0.1, in_w, in_d, skirt_h + 0.2, max(1.5, p.corner_radius - p.pan_skirt_thickness))
    sk_front_in = _rounded_prism(0.0, pan_cy, p.pan_skirt_bottom_z - 0.1, in_w, in_d, skirt_h + 0.2, max(1.0, p.pan_front_corner_r - p.pan_skirt_thickness))
    sk_in = (sk_rear_in & _box_at(0.0, p.pan_y_max - pan_d * 0.25, p.pan_skirt_bottom_z - 0.2, p.width + 2.0, pan_d * 0.5 + 1.0, skirt_h + 0.4)) + (
        sk_front_in & _box_at(0.0, p.pan_y_min + pan_d * 0.25, p.pan_skirt_bottom_z - 0.2, p.width + 2.0, pan_d * 0.5 + 1.0, skirt_h + 0.4)
    )
    skirt = sk_out - sk_in

    # 3. Load-End Pedestal (X = -40.5 .. -14.5, Y = p.lc_y, Z = 18.7 .. 30.0)
    ped_z0 = p.lc_mount_z + p.lc_height  # 18.7 mm
    ped_cx = (p.lc_pedestal_x_min + p.lc_pedestal_x_max) * 0.5
    ped_len = p.lc_pedestal_x_max - p.lc_pedestal_x_min
    pedestal = _box_at(ped_cx, p.lc_y, ped_z0, ped_len, p.lc_pedestal_width, plate_z0 - ped_z0 + 0.2)

    # 4. Two longitudinal stiffening ribs ONLY along load-cell corridor (Y = lc_y ± 5.2, keeping Y >= 70 rib-free!)
    ribs = []
    for sy in (-1, 1):
        ribs.append(_box_at(0.0, p.lc_y + sy * 5.2, plate_z0 - 3.0, 82.0, 2.2, 3.1))

    pan = plate + skirt + pedestal + Compound(children=ribs)

    # 5. Cut 2x M5 support-free counterbores in pedestal + cup ring (clear of M5 holes)
    subtractions: list[Part] = []
    for hx in p.lc_load_hole_xs:
        subtractions.append(
            _support_free_cb_down(
                hx,
                p.lc_y,
                p.pan_top_z + 0.05,
                ped_z0 - 0.1,
                p.pan_lc_cb_d,
                p.pan_lc_cb_depth,
                p.pan_lc_clearance_d,
            )
        )

    if p.include_pan_ring:
        ring_out = Location((0.0, pan_cy, p.pan_top_z - 0.25)) * Cylinder(28.2, 0.3, align=(Align.CENTER, Align.CENTER, Align.MIN))
        ring_in = Location((0.0, pan_cy, p.pan_top_z - 0.30)) * Cylinder(27.2, 0.4, align=(Align.CENTER, Align.CENTER, Align.MIN))
        subtractions.append(ring_out - ring_in)

    result = pan - Compound(children=subtractions)
    result.label = "WeighingPan"
    return result


def build_weighing_pan(p: ScaleParams) -> Part:
    """Return weighing pan oriented flat top-face-down on Z=0 for support-free printing."""
    part = _place_on_bed(build_weighing_pan_asm(p))
    part.label = "WeighingPan_Print"
    return part


# ---------------------------------------------------------------------------
# 4. Retainers, Spacers & Screw Caps (all flat on Z=0)
# ---------------------------------------------------------------------------

def _make_dual_foot_retainer(
    span_len: float,
    width: float,
    hole_pitch: float,
    hole_d: float,
    foot_offset: float,
    foot_len: float,
    foot_drop: float,
    bridge_arch_h: float = 0.0,
) -> Part:
    """Flat M1.7x6 screw-down bridge clamp with dual edge feet (avoids central SMD ICs)."""
    bar = _rounded_prism(0.0, 0.0, 0.0, span_len, width, 2.0, 1.8)
    if bridge_arch_h > 0.0:
        # Thin center relief on bottom side so central IC clears cleanly (prints as short flat bridge)
        relief_w = max(4.0, (foot_offset - foot_len * 0.5) * 2.0)
        bar = bar - _box_at(0.0, 0.0, -0.1, relief_w, width + 0.2, bridge_arch_h + 0.1)
    feet = []
    for sx in (-1, 1):
        feet.append(_box_at(sx * foot_offset, 0.0, 1.9, foot_len, width - 0.4, foot_drop + 0.1))
    holes = []
    for sx in (-1, 1):
        holes.append(
            Location((sx * hole_pitch * 0.5, 0.0, -0.1))
            * Cylinder(hole_d * 0.5, 2.3, align=(Align.CENTER, Align.CENTER, Align.MIN))
        )
    return (bar + Compound(children=feet)) - Compound(children=holes)


def build_switch_retainer_asm(p: ScaleParams) -> Part:
    """Full-contact switch hold-down plate + 2.6 mm backstop block in assembly coordinates."""
    sw_boss_x = p.sw_wall_thin_x - p.sw_body_d - 2.6  # 41.6
    sw_back_x = p.sw_wall_thin_x - p.sw_body_d        # 44.2
    z_boss_top = p.sw_center_z + p.sw_body_h * 0.5    # 14.0

    x_min = sw_boss_x - 2.2                           # 39.4
    x_max = p.sw_wall_thin_x - 0.8                    # 48.4 (covers 4.2 mm of switch top!)
    plate = _rounded_prism((x_min + x_max) * 0.5, p.sw_y, z_boss_top, x_max - x_min, 21.2, 2.0, 1.4)

    # Integral backstop block pressing 0.1 mm behind switch back face, stopping 0.3 mm above pin bends
    bs_x_min = sw_boss_x + 0.8                        # 42.4
    bs_x_max = sw_back_x - 0.1                        # 44.1
    backstop = _box_at((bs_x_min + bs_x_max) * 0.5, p.sw_y, z_boss_top - 2.6, bs_x_max - bs_x_min, 10.8, 2.7)

    holes = Compound(
        children=[
            Location((sw_boss_x, p.sw_y + sy * 7.8, z_boss_top - 0.1))
            * Cylinder(p.m17_clearance_d * 0.5, 2.3, align=(Align.CENTER, Align.CENTER, Align.MIN))
            for sy in (-1, 1)
        ]
    )
    part = (plate + backstop) - holes
    part.label = "SwitchRetainer"
    return part


def build_retainers_and_spacers(p: ScaleParams) -> Compound:
    """Build all printable clamps, battery spacers, and pan caps laid flat on Z=0."""
    items: list[Part] = []

    # 1. OLED Retainer (bosses at Z=24.5, OLED PCB bottom Z=27.6 -> 3.1 mm step, offset tab reaches PCB edge)
    oled_bar = _rounded_prism(0.0, 0.0, 0.0, 25.0, 5.0, 2.0, 1.6)
    oled_tab = _box_at(0.0, -3.2, 0.0, 14.0, 3.6, 2.0) + _box_at(0.0, -3.8, 1.9, 14.0, 2.4, 3.1)
    oled_holes = Compound(
        children=[
            Location((sx * 9.5, 0.0, -0.1))
            * Cylinder(p.m17_clearance_d * 0.5, 2.3, align=(Align.CENTER, Align.CENTER, Align.MIN))
            for sx in (-1, 1)
        ]
    )
    oled_ret = (oled_bar + oled_tab) - oled_holes
    items.append(Location((0.0, 0.0, 0.0)) * oled_ret)

    # 2. Touch Retainer (bosses at Z=24.7, PCB bottom Z=28.6 -> 3.9 mm step, dual edge feet clear center IC)
    if p.touch_option == "hw763":
        t_pitch = p.hw763_l + 5.8
        t_foot_off = p.hw763_l * 0.5 - 1.5
    else:
        t_pitch = p.blue_l + 5.8
        t_foot_off = p.blue_l * 0.5 - 2.0
    touch_ret = _make_dual_foot_retainer(
        t_pitch + 5.5, 5.0, t_pitch, p.m17_clearance_d, t_foot_off, 2.4, 3.8
    )
    items.append(Location((0.0, 9.0, 0.0)) * touch_ret)

    # 3. ESP32-C3 SuperMini Retainer (bosses Z=6.6, PCB top Z=6.2 -> 0.4 mm step, clears center QFN/buttons)
    c3_pitch = p.c3_w + 2.0 * p.pcb_xy_clearance + 4.8
    c3_ret = _make_dual_foot_retainer(
        c3_pitch + 5.5, 5.0, c3_pitch, p.m17_clearance_d, p.c3_w * 0.5 - 1.6, 2.2, 0.4
    )
    items.append(Location((0.0, 17.5, 0.0)) * c3_ret)

    # 4. HX711 Retainer (bosses Z=6.6, PCB top Z=6.2 -> 0.4 mm step, dual feet clear center SOIC-16)
    hx_pitch = p.hx_w + 2.0 * p.pcb_xy_clearance + 4.8
    hx_ret = _make_dual_foot_retainer(
        hx_pitch + 5.5, 5.0, hx_pitch, p.m17_clearance_d, p.hx_w * 0.5 - 1.6, 2.2, 0.4
    )
    items.append(Location((0.0, 26.0, 0.0)) * hx_ret)

    # 5. Power Switch Full-Contact Backstop + Top Hold-Down Retainer (printed upside-down, 0 supports)
    sw_ret_print = _place_on_bed(build_switch_retainer_asm(p))
    items.append(Location((0.0, 36.5, 0.0)) * (Rot(0, 0, 90) * sw_ret_print))

    # 6. 2x Vertical Battery Top Clamps (M3x12, printed upside-down: 1.0mm top cap on Z=0, 2.0mm post seat)
    for i in range(2):
        clamp_cap = _rounded_prism(0.0, 0.0, 0.0, 5.6, 13.8, 1.0, 1.4)
        clamp_seat = _box_at(0.0, 3.6, 0.9, 5.6, 6.4, 2.1)
        clamp_hole = Location((0.0, 4.1, -0.1)) * Cylinder(
            p.m3_clearance_d * 0.5, 3.3, align=(Align.CENTER, Align.CENTER, Align.MIN)
        )
        bat_clamp = (clamp_cap + clamp_seat) - clamp_hole
        items.append(Location((-14.0 + i * 10.0, -13.0, 0.0)) * bat_clamp)

    # 7. 2x Optional Flush Pan M5 Counterbore Screw Caps (OD 10.4 mm, 1.2 mm thick)
    for i in range(2):
        cap = Location((13.0 + i * 13.0, -13.0, 0.0)) * Cylinder(
            5.2, 1.2, align=(Align.CENTER, Align.CENTER, Align.MIN)
        )
        items.append(cap)

    comp = Compound(children=items)
    comp.label = "RetainersAndSpacers"
    return comp
