"""Parametric, 100% support-free build123d geometry for the Waveshare 1.46" Lelit front-edge mount.

Updated design:
  - Integrated ENCLOSED front cowl hides 100% of the 12-o'clock 90° USB-C adapter, cable, and
    mounting hooks from the front view (cable exits only out the rear behind the Lelit rim).
  - Twin tight-fit U-hook clips grip the measured 2.2 mm thick x 7.8 mm tall Lelit Elizabeth
    front edge with a subtle bottom friction pinch and entry chamfer (no bulky under-mat tongue).
"""

from __future__ import annotations

import math

from build123d import (
    Box,
    BuildPart,
    BuildSketch,
    Cone,
    Cylinder,
    Locations,
    Part,
    Plane,
    Polygon,
    Pos,
    RectangleRounded,
    Rot,
    SlotOverall,
    chamfer,
    extrude,
    fillet,
)

from params import MountParams


def _dovetail_profile_xy(p: MountParams, cx: float, shrink: float = 0.0) -> list[tuple[float, float]]:
    """Dovetail in XY: narrow neck opens at cheek_rear_y, flares forward (-Y) into cowl."""
    y_open = p.cheek_rear_y
    nw = p.dt_neck_w * 0.5 - shrink
    bw = p.dt_base_w * 0.5 - shrink
    y_front = y_open - (p.dt_depth_y - shrink)
    return [
        (cx - nw, y_open + (0.05 if shrink == 0.0 else 0.25)),
        (cx + nw, y_open + (0.05 if shrink == 0.0 else 0.25)),
        (cx + bw, y_front),
        (cx - bw, y_front),
    ]


def _make_dovetail_prism(p: MountParams, cx: float, z_bot: float, z_top: float, shrink: float = 0.0) -> Part:
    pts = _dovetail_profile_xy(p, cx, shrink=shrink)
    h = z_top - z_bot
    with BuildPart() as bp:
        with BuildSketch(Plane.XY.offset(z_bot)):
            Polygon(*pts, align=None)
        extrude(amount=h)
    return bp.part


def _make_pod_rear_cover_shape(
    p: MountParams,
    shrink_r: float = 0.0,
    y_min: float = -1.8,
    y_max: float = -0.08,
) -> Part:
    """D-notched circular profile for the flush rear retainer cover (and matching pod recess)."""
    radius = (p.cover_recess_dia * 0.5) - shrink_r
    depth = y_max - y_min
    cy = 0.5 * (y_min + y_max)
    cz = p.pod_center_z

    disc = Pos(0.0, cy, cz) * Rot(90, 0, 0) * Cylinder(radius=radius, height=depth)

    # Clear top 12-o'clock USB-C zone & dovetail hook entry cleanly below cheek_bottom_z
    cut_z_bot = p.cheek_bottom_z - (0.0 if shrink_r == 0.0 else 0.15)
    top_cut_h = 30.0
    top_cut = (
        Pos(0.0, cy, cut_z_bot + top_cut_h * 0.5)
        * Box(p.cowl_width + 4.0, depth + 2.0, top_cut_h)
    )
    return disc - top_cut


def build_slim_front_pod(p: MountParams) -> Part:
    """Sleek circular pod + seamless enclosed upper cowl hiding the 90° USB-C adapter & hooks."""
    cz = p.pod_center_z
    y_front = p.pod_front_y
    y_back = -0.08
    body_d = y_back - y_front
    body_cy = 0.5 * (y_front + y_back)

    # 1. Outer circular pod cylinder (flush front face at y_front)
    pod = Pos(0.0, body_cy, cz) * Rot(90, 0, 0) * Cylinder(radius=p.pod_od * 0.5, height=body_d)

    # 2. Integrated enclosed front cowl (seamless flush front face hiding cable & hooks)
    cowl_z_bot = cz  # blends smoothly into upper half of the circular pod
    cowl_h = p.cowl_top_z - cowl_z_bot
    cowl_cz = 0.5 * (cowl_z_bot + p.cowl_top_z)
    cowl_d = p.cheek_rear_y - y_front  # ends at cheek_rear_y (-2.55) to house hook strap flush

    with BuildPart() as cp:
        with BuildSketch(Plane.XZ.offset(-y_front)):
            with Locations((0.0, cowl_cz)):
                RectangleRounded(p.cowl_width, cowl_h, radius=p.cowl_corner_r)
        extrude(amount=-cowl_d)
    cowl = cp.part
    pod = pod + cowl

    # Re-add solid front outer face rounding/bevel on circular perimeter (subtle clean chamfer)
    try:
        front_edges = [
            e for e in pod.edges()
            if abs(e.bounding_box().min.Y - y_front) < 0.05
            and abs(e.bounding_box().max.Y - y_front) < 0.05
        ]
        if front_edges:
            pod = chamfer(front_edges, length=p.outer_front_chamfer)
    except Exception:
        pass

    # 3. Front display viewing window (Ø 40.2 mm) + 45° comfort chamfer
    win_len = p.front_bezel_t + 1.0
    win = (
        Pos(0.0, y_front + p.front_bezel_t * 0.5 - 0.1, cz)
        * Rot(90, 0, 0)
        * Cylinder(radius=p.front_window_dia * 0.5, height=win_len)
    )
    pod = pod - win
    try:
        win_edges = [
            e for e in pod.edges()
            if abs(e.bounding_box().min.Y - y_front) < 0.05
            and abs(e.bounding_box().max.Y - y_front) < 0.05
            and p.front_window_dia * 0.85 < e.bounding_box().size.X < p.front_window_dia * 1.15
        ]
        if win_edges:
            pod = chamfer(win_edges, length=p.front_chamfer)
    except Exception:
        pass

    # 4. Single straight-through cylindrical bore (Ø 45.40 mm) — no rear undercut
    #    Lets the entire Ø 44.8 × 12.2 mm display drop straight in from the back.
    bore_y_start = y_front + p.front_bezel_t
    bore_d = (y_back + 0.2) - bore_y_start
    display_bore = (
        Pos(0.0, bore_y_start + bore_d * 0.5, cz)
        * Rot(90, 0, 0)
        * Cylinder(radius=p.display_bore_dia * 0.5, height=bore_d)
    )
    pod = pod - display_bore

    # 5. Carve clean rear cover recess pocket (M2 pilot holes go straight into solid 5.9 mm wall)
    cover_pocket = _make_pod_rear_cover_shape(p, shrink_r=0.0, y_min=p.cover_front_y, y_max=y_back + 0.2)
    pod = pod - cover_pocket

    # Carve clean rear strap recess behind the upper cowl (Z >= cheek_bottom_z) so twin hooks sit flush
    strap_pocket_y_min = p.cheek_rear_y
    strap_pocket_d = (y_back + 0.3) - strap_pocket_y_min
    strap_pocket_h = (p.cowl_top_z + 1.0) - p.cheek_bottom_z
    strap_pocket = (
        Pos(0.0, strap_pocket_y_min + strap_pocket_d * 0.5, p.cheek_bottom_z + strap_pocket_h * 0.5)
        * Box(p.cowl_width + 0.4, strap_pocket_d, strap_pocket_h)
    )
    pod = pod - strap_pocket

    # Drill 2x M2 self-tapping pilot holes into the bosses
    pilot_len = 6.2
    for ang_deg in p.m2_boss_angles_deg:
        rad = math.radians(ang_deg)
        bx = p.m2_boss_r * math.cos(rad)
        bz = cz + p.m2_boss_r * math.sin(rad)
        pilot = (
            Pos(bx, p.cover_front_y - pilot_len * 0.5 + 0.1, bz)
            * Rot(90, 0, 0)
            * Cylinder(radius=p.m2_pilot_d * 0.5, height=pilot_len)
        )
        pod = pod - pilot

    # 6b. Twin rear-extending anti-rotation cradle walls flanking the 13.5 mm USB-C slot
    #     Extends back to y_back (-0.08) between the hooks (|X| <= 13.6 < cheek_x_inner 14.2)
    #     to grip the full depth of the 12.8 mm 90° USB-C adapter and stop display rotation.
    cradle_x_in = p.usbc_chamber_w * 0.5          # 6.75 mm
    cradle_x_out = p.cheek_x_inner - 0.60         # 13.60 mm (0.60 mm clear of hooks)
    cradle_w = cradle_x_out - cradle_x_in
    cradle_cx = 0.5 * (cradle_x_in + cradle_x_out)
    cradle_y_front = p.cheek_rear_y - 1.0
    cradle_d = y_back - cradle_y_front
    cradle_cy = 0.5 * (cradle_y_front + y_back)
    cradle_z_bot = p.cheek_bottom_z
    cradle_z_top = p.cowl_top_z - p.cowl_roof_t
    cradle_h = cradle_z_top - cradle_z_bot
    cradle_cz = 0.5 * (cradle_z_bot + cradle_z_top)
    for side in (-1, 1):
        cheek = Pos(side * cradle_cx, cradle_cy, cradle_cz) * Box(cradle_w, cradle_d, cradle_h)
        pod = pod + cheek
    # Re-cut display bore & cover pocket so the circular drop-in bore stays 100% unobstructed
    pod = pod - display_bore
    pod = pod - cover_pocket

    # 7. Hollow internal 12-o'clock USB-C chamber (SOLID front wall kept intact at Y = y_front..bore_y_start!)
    cham_y_start = bore_y_start
    cham_d = (y_back - cham_y_start) + 1.0
    cham_z_bot = cz + p.pcb_dia * 0.5 - 2.6
    cham_z_top = p.cowl_top_z - p.cowl_roof_t
    cham_h = cham_z_top - cham_z_bot
    usbc_chamber = (
        Pos(0.0, cham_y_start + cham_d * 0.5, cham_z_bot + cham_h * 0.5)
        * Box(p.usbc_chamber_w, cham_d, cham_h)
    )
    pod = pod - usbc_chamber

    # 8. Side speaker vent slots (4 per side, lower half, support-free)
    for side in (-1, 1):
        for i in range(4):
            z_slot = cz - 11.5 + i * 3.4
            vent_y = bore_y_start + p.board_stack_t * 0.55
            with BuildPart() as vp:
                with BuildSketch(Plane.YZ.offset(side * (p.pod_od * 0.5 - 4.0))):
                    with Locations((vent_y, z_slot)):
                        SlotOverall(6.0, 1.55)
                extrude(amount=side * 8.0)
            pod = pod - vp.part

    # 9. Cut twin vertical stopped dovetail slots on the rear face of the cowl flanking the USB-C chamber
    for side in (-1, 1):
        cx = side * p.cheek_center_x
        dt_cut = _make_dovetail_prism(
            p,
            cx=cx,
            z_bot=p.cheek_bottom_z - 0.5,
            z_top=p.dt_top_z,
            shrink=0.0,
        )
        pod = pod - dt_cut

    # 10. Twin rear keyhole entry bays directly below each dovetail slot (open out the back +Y)
    #     Allows inserting the already-printed hook clips straight forward (-Y) before installing the
    #     display & rear cover, then sliding them UP (+Z) ~13 mm into the stopped dovetail slots.
    #     Once the display & rear cover are fitted, the hooks are captive and cannot slide out.
    bay_y_front = p.cheek_rear_y - p.dt_depth_y - 0.15  # -5.70 mm (clears 5.37 mm tenon front)
    bay_y_back = 0.30
    bay_d = bay_y_back - bay_y_front
    bay_cy = 0.5 * (bay_y_front + bay_y_back)
    bay_z_bot = p.cheek_bottom_z + p.hook_insert_dz - 0.30
    bay_z_top = p.cheek_bottom_z + 0.10                 # merges cleanly into dovetail slot
    bay_h = bay_z_top - bay_z_bot
    bay_cz = 0.5 * (bay_z_bot + bay_z_top)
    bay_w = p.cheek_width + 0.40                        # 8.00 mm (clears 7.60 mm strap)
    for side in (-1, 1):
        cx = side * p.cheek_center_x
        entry_bay = Pos(cx, bay_cy, bay_cz) * Box(bay_w, bay_d, bay_h)
        pod = pod - entry_bay

    return pod


def build_rear_retainer_cover(p: MountParams) -> Part:
    """Flush rear retainer cover (Y = -1.8 .. -0.08), right-side bump, 2x M2 45° CSK & speaker grille."""
    cz = p.pod_center_z
    cover = _make_pod_rear_cover_shape(
        p,
        shrink_r=p.cover_xy_clear,
        y_min=p.cover_front_y,
        y_max=-0.08,
    )
    cy = 0.5 * (p.cover_front_y - 0.08)
    depth = (-0.08) - p.cover_front_y

    # Right-side (back view = -X) support bump protruding forward (-Y) for 10.02 mm speaker side
    bump_y_back = p.cover_front_y + 0.10
    with BuildPart() as bp_bump:
        with BuildSketch(Plane.XZ.offset(-bump_y_back)):
            with Locations((p.right_bump_cx, cz + p.right_bump_cz_rel)):
                RectangleRounded(p.right_bump_w, p.right_bump_h_z, radius=p.right_bump_r)
        extrude(amount=p.right_bump_h + 0.10)  # Plane.XZ normal is -Y -> extends to cover_front_y - right_bump_h
    bump_clip = (
        Pos(0.0, p.cover_front_y - p.right_bump_h * 0.5, cz)
        * Rot(90, 0, 0)
        * Cylinder(radius=p.right_bump_clip_r, height=p.right_bump_h + 1.0)
    )
    cover = cover + (bp_bump.part & bump_clip)

    # 2x M2 45° conical countersunk clearance holes (enclosed inside Ø53.4 cover)
    csk_h = (p.m2_csk_d - p.m2_clear_d) * 0.5
    for ang_deg in p.m2_boss_angles_deg:
        rad = math.radians(ang_deg)
        bx = p.m2_boss_r * math.cos(rad)
        bz = cz + p.m2_boss_r * math.sin(rad)
        thru = Pos(bx, cy, bz) * Rot(90, 0, 0) * Cylinder(radius=p.m2_clear_d * 0.5, height=depth + 1.0)
        cover = cover - thru
        # Rot(90, 0, 0): Cone bottom (-Z) maps to +Y (outer face -0.08), top (+Z) maps to -Y (inner)
        csk_cone = (
            Pos(bx, -0.08 - csk_h * 0.5 + 0.01, bz)
            * Rot(90, 0, 0)
            * Cone(bottom_radius=p.m2_csk_d * 0.5, top_radius=p.m2_clear_d * 0.5, height=csk_h + 0.02)
        )
        cover = cover - csk_cone

    # Central rear acoustic speaker grille slots (punch cleanly through plate + bump inner edge)
    for i in range(4):
        sz = cz - 7.5 + i * 5.0
        sw = 20.0 if i in (1, 2) else 14.0
        with BuildPart() as sp:
            with BuildSketch(Plane.XZ):
                with Locations((0.0, sz)):
                    SlotOverall(sw, 2.2)
            extrude(amount=depth + p.right_bump_h + 4.0, both=True)
        cover = cover - sp.part

    # BOOT / RST pinhole access
    for px in (-8.5, 8.5):
        ph = Pos(px, cy, cz - 14.8) * Rot(90, 0, 0) * Cylinder(radius=1.5, height=depth + 1.0)
        cover = cover - ph

    return cover


def build_lelit_edge_hook(p: MountParams, side: int) -> Part:
    """Tight-fit inverted-U saddle hook for the measured 2.2 mm x 7.8 mm Lelit front edge.

    Hidden completely behind the enclosed 36 mm front cowl.
    Subtle inward taper from hook_slot_top_w (2.36 mm) to hook_slot_bot_w (2.24 mm) creates a
    snug PETG friction grip with an angled lead-in chamfer at the bottom rear jaw tip.
    """
    cx = side * p.cheek_center_x
    w = p.cheek_width
    wt = p.hook_wall_t

    y_strap_back = -0.02                       # snug against Lelit front face (Y = 0)
    y_strap_front = y_strap_back - wt          # -2.42 mm (0.13 mm clear of cowl rear at -2.55 mm)

    tenon_z_bot = p.cheek_bottom_z + 0.45
    tenon_z_top = p.dt_top_z - 0.15

    # 1. Forward-projecting dovetail tenon
    tenon = _make_dovetail_prism(
        p,
        cx=cx,
        z_bot=tenon_z_bot,
        z_top=tenon_z_top,
        shrink=p.dovetail_clear,
    )

    # 2. Front vertical strap spans tenon height; inverted-U clip branches rearward over 2.2 x 7.8 mm edge
    top_inner_z = p.rim_top_clear
    top_outer_z = top_inner_z + wt
    y_jaw_inner_top = y_strap_back + p.hook_slot_top_w   # +2.34 mm
    y_jaw_inner_bot = y_strap_back + p.hook_slot_bot_w   # +2.22 mm (snug 0.02 mm clear on mockup!)
    y_jaw_outer = y_jaw_inner_top + wt                   # +4.74 mm
    z_jaw_bot = -p.hook_inner_drop                       # -7.20 mm (0.60 mm clear of 7.80 max height)
    lead_in = 0.65                                       # gentle angled entry chamfer

    pts_yz = [
        (y_strap_front, tenon_z_bot),
        (y_strap_front, tenon_z_top),
        (y_strap_back, tenon_z_top),
        (y_strap_back, top_outer_z),
        (y_jaw_outer, top_outer_z),
        (y_jaw_outer, z_jaw_bot),
        (y_jaw_inner_bot + lead_in, z_jaw_bot),
        (y_jaw_inner_bot, z_jaw_bot + lead_in),
        (y_jaw_inner_top, top_inner_z),
        (y_strap_back, top_inner_z),
        (y_strap_back, tenon_z_bot),
    ]

    with BuildPart() as bp:
        with BuildSketch(Plane.YZ.offset(cx - w * 0.5)):
            Polygon(*pts_yz, align=None)
        extrude(amount=w)
    strap = bp.part

    try:
        top_edges = [
            e for e in strap.edges()
            if e.bounding_box().size.X > w * 0.9
            and abs(e.bounding_box().min.Z - top_outer_z) < 0.05
            and abs(e.bounding_box().max.Z - top_outer_z) < 0.05
        ]
        if top_edges:
            strap = fillet(top_edges, radius=0.8)
    except Exception:
        pass

    return strap + tenon


def orient_pod_for_print(part: Part) -> Part:
    """Orient front-face-down (-Y resting flat on Z=0) for seamless PEI bezel/cowl & 0 supports."""
    oriented = Rot(-90, 0, 0) * part
    bb = oriented.bounding_box()
    return Pos(-0.5 * (bb.min.X + bb.max.X), -0.5 * (bb.min.Y + bb.max.Y), -bb.min.Z) * oriented


def orient_cover_for_print(part: Part) -> Part:
    """Orient rear cover outer-face-down on Z=0 (right-side bump pointing UP, 0 supports)."""
    oriented = Rot(-90, 0, 0) * part
    bb = oriented.bounding_box()
    return Pos(-0.5 * (bb.min.X + bb.max.X), -0.5 * (bb.min.Y + bb.max.Y), -bb.min.Z) * oriented


def orient_hook_for_print(part: Part) -> Part:
    """Orient hook side-down (X vertical on Z=0) for maximum U-bend strength & 0 supports."""
    oriented = Rot(0, 90, 0) * part
    bb = oriented.bounding_box()
    return Pos(-0.5 * (bb.min.X + bb.max.X), -0.5 * (bb.min.Y + bb.max.Y), -bb.min.Z) * oriented
