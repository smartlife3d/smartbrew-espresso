"""Parametric, 100% support-free build123d geometry for the Waveshare 2.0" Landscape Lelit mount.

3-part print (PETG/ASA, zero supports):
  1. slim_front_pod.stl      — Landscape bezel (75.8 x 48.3 x 21.95 mm) with straight-through
                               59.1 x 37.4 mm drop-in bore, slim enclosed left side cowl hiding
                               the 11.0 mm ext / 12.8 mm W 90° USB-C adapter (13.5 mm cradle),
                               and 4x M2 pilot bosses. UNCHANGED from previous revision!
  2. rear_retainer_cover.stl — Flush 180°-reversible rear plate with USB-C pass-through U-notch,
                               4x symmetric standoff pads, internal horizontal mount bar with
                               2x blind M2 pilot holes & 2x alignment sockets on Z = cz, 4x
                               unobstructed vents, symmetric BOOT/RST pinholes, 4x M2 CSK holes.
  3. top_stand.stl           — Rock-solid 15°-tilted top-of-machine stand with wide anti-tip
                               base, twin rear buttress fins (36 mm open tool channel), 2x
                               alignment pins, and 2x rear M2 CSK screw holes.
"""

from __future__ import annotations

import math

from build123d import (
    Box,
    BuildPart,
    BuildSketch,
    Cone,
    Cylinder,
    Location,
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


def _rounded_plate_xz(cx: float, y_min: float, y_max: float, cz: float, w: float, h: float, r: float) -> Part:
    d = y_max - y_min
    with BuildPart() as bp:
        with BuildSketch(Plane.XZ.offset(-y_min)):
            with Locations((cx, cz)):
                RectangleRounded(w, h, radius=r)
        extrude(amount=-d)
    return bp.part


def pod_to_world_loc(p: MountParams) -> Location:
    """Places pod-local (0, cover_back_y, pod_center_z) at world (0, 0, stand_pod_rear_center_z) tilted back."""
    return (
        Pos(0.0, 0.0, p.stand_pod_rear_center_z)
        * Rot(-p.stand_tilt_deg, 0.0, 0.0)
        * Pos(0.0, -p.cover_back_y, -p.pod_center_z)
    )


def build_slim_front_pod(p: MountParams) -> Part:
    """Landscape pod + seamless enclosed left side cowl hiding the 12.8 mm 90° USB-C adapter."""
    cz = p.pod_center_z
    y_front = p.pod_front_y
    y_back = p.pod_back_y

    # 1. Unified outer shell: main pod + seamless left cowl extension (cowl_x_min .. pod_x_max)
    shell_w = p.pod_x_max - p.cowl_x_min
    shell_cx = 0.5 * (p.cowl_x_min + p.pod_x_max)
    pod = _rounded_plate_xz(shell_cx, y_front, y_back, cz, shell_w, p.pod_h, p.pod_outer_r)

    # Outer front perimeter chamfer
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

    # 2. Front viewing window centered on active LCD (+1.39 mm) with 45° comfort chamfer
    win = _rounded_plate_xz(
        p.active_cx, y_front - 0.5, y_front + p.front_bezel_t + 0.5, cz,
        p.window_w, p.window_h, p.front_window_r
    )
    pod = pod - win
    try:
        win_edges = [
            e for e in pod.edges()
            if abs(e.bounding_box().min.Y - y_front) < 0.05
            and abs(e.bounding_box().max.Y - y_front) < 0.05
            and p.window_w * 0.80 < e.bounding_box().size.X < p.window_w * 1.20
        ]
        if win_edges:
            pod = chamfer(win_edges, length=p.front_chamfer)
    except Exception:
        pass

    # 3. Single straight-through rectangular drop-in bore (59.10 x 37.40 mm) — no rear undercut
    bore_y_start = y_front + p.front_bezel_t
    bore = _rounded_plate_xz(0.0, bore_y_start, y_back + 0.5, cz, p.bore_w, p.bore_h, p.bore_r)
    pod = pod - bore

    # 4. Rear cover recess pocket (leaves solid 1.2 mm outer rim + encloses 4x M2 CSK cleanly)
    recess_r = max(1.0, p.pod_outer_r - 1.20)
    recess = _rounded_plate_xz(0.0, p.cover_front_y, y_back + 0.5, cz, p.cover_recess_w, p.cover_recess_h, recess_r)
    pod = pod - recess

    # 5. Drill 4x M2 self-tapping pilot holes straight into the 4 corner bosses
    pilot_len = 8.0
    for bx, bz in p.m2_boss_xy:
        pilot = (
            Pos(bx, p.cover_front_y - pilot_len * 0.5 + 0.1, bz)
            * Rot(90, 0, 0)
            * Cylinder(radius=p.m2_pilot_d * 0.5, height=pilot_len)
        )
        pod = pod - pilot

    # 6. Enclosed left-side USB-C chamber (keeps solid front wall Y = y_front .. bore_y_start intact!)
    #    Snug 13.50 mm vertical height (cz ± 6.75) acts as a built-in anti-rotation cradle
    #    for the 12.80 mm 90° USB-C adapter (0.35 mm/side clearance).
    cham_x_min = p.cowl_x_min + 2.40  # leaves solid 2.4 mm left outer wall hiding adapter & cable!
    cham_x_max = -p.bore_w * 0.5 + 1.0  # connects smoothly into display bore
    cham_w = cham_x_max - cham_x_min
    cham_cx = 0.5 * (cham_x_min + cham_x_max)
    cham_d = (y_back + 0.5) - bore_y_start
    cham_cy = bore_y_start + cham_d * 0.5
    usbc_chamber = Pos(cham_cx, cham_cy, cz) * Box(cham_w, cham_d, p.usbc_chamber_h)
    pod = pod - usbc_chamber

    # 7. Subtle ventilation slots on the right (+X) wall (support-free)
    for i in range(4):
        z_slot = cz - 9.0 + i * 6.0
        vent_y = bore_y_start + 8.0
        with BuildPart() as vp:
            with BuildSketch(Plane.YZ.offset(p.pod_x_max - 6.0)):
                with Locations((vent_y, z_slot)):
                    SlotOverall(7.0, 1.8)
            extrude(amount=8.0)
        pod = pod - vp.part

    return pod


def build_rear_retainer_cover(p: MountParams) -> Part:
    """Flush 180°-reversible rear cover with bolted stand mount bar, 2x M2 pilots & 2x pin sockets."""
    cz = p.pod_center_z
    y_front = p.cover_front_y
    y_back = p.cover_back_y
    depth = y_back - y_front
    cy = 0.5 * (y_front + y_back)

    # 1. Main flush cover plate (Y = -4.35 .. -2.55)
    cover = _rounded_plate_xz(0.0, y_front, y_back, cz, p.cover_w, p.cover_h, p.cover_r)

    # 2. Internal horizontal mounting bar on Z = cz (extends forward to Y = -9.35 mm; clears PCB & headers)
    bar_y_front = y_front - p.cover_mount_bar_depth
    bar_d = (y_front + 0.2) - bar_y_front
    bar_cy = bar_y_front + bar_d * 0.5
    mount_bar = Pos(0.0, bar_cy, cz) * Box(p.cover_mount_bar_w, bar_d, p.cover_mount_bar_h)
    cover = cover + mount_bar

    # 3. 4x symmetric horizontal standoff support pads (clear all 28 header pins in both orientations)
    glass_y0 = p.pod_front_y + p.front_bezel_t + 0.05
    pad_y_front = glass_y0 + p.standoff_t + 0.30
    pad_len = (y_front + 0.1) - pad_y_front
    pad_cy = pad_y_front + pad_len * 0.5
    if pad_len > 0.2:
        pad_w = 4.20
        pad_h = 4.20
        pad_cx_abs = 22.30  # |X| = 20.20 .. 24.40 (clears header rows ±19.60)
        for sx in (-1, 1):
            for sz in (-1, 1):
                pad = Pos(sx * pad_cx_abs, pad_cy, cz + sz * 14.50) * Box(pad_w, pad_len, pad_h)
                cover = cover + pad

    # 4. 2x blind M2 self-tapping pilot holes on Z = cz (from y_back forward 5.80 mm; 1.0 mm solid cap)
    pilot_d = p.cover_mount_pilot_depth + 0.2
    pilot_cy = y_back + 0.2 - pilot_d * 0.5
    for sx in (-1, 1):
        pilot = (
            Pos(sx * p.stand_screw_x, pilot_cy, cz)
            * Rot(90, 0, 0)
            * Cylinder(radius=p.m2_pilot_d * 0.5, height=pilot_d)
        )
        cover = cover - pilot

    # 5. 2x blind alignment pin sockets on Z = cz (Ø3.80 x 1.30 mm deep)
    sock_d = p.stand_pin_hole_depth + 0.2
    sock_cy = y_back + 0.2 - sock_d * 0.5
    for sx in (-1, 1):
        sock = (
            Pos(sx * p.stand_pin_x, sock_cy, cz)
            * Rot(90, 0, 0)
            * Cylinder(radius=p.stand_pin_hole_d * 0.5, height=sock_d)
        )
        cover = cover - sock

    # 6. Left-edge USB-C pass-through U-notch (flips with pod/cover for USB-LEFT & USB-RIGHT)
    notch_x_min = -(p.cover_w * 0.5 + 1.0)
    notch_x_max = p.cover_usbc_notch_x_max
    notch_w = notch_x_max - notch_x_min
    notch_cx = 0.5 * (notch_x_min + notch_x_max)
    notch = Pos(notch_cx, cy, cz) * Box(notch_w, depth + 2.0, p.usbc_chamber_h)
    cover = cover - notch

    # 7. 4x M2 45° conical countersunk clearance holes along top/bottom straight lands
    csk_h = (p.m2_csk_d - p.m2_clear_d) * 0.5
    for bx, bz in p.m2_boss_xy:
        thru = Pos(bx, cy, bz) * Rot(90, 0, 0) * Cylinder(radius=p.m2_clear_d * 0.5, height=depth + 1.0)
        cover = cover - thru
        csk_cone = (
            Pos(bx, y_back - csk_h * 0.5 + 0.01, bz)
            * Rot(90, 0, 0)
            * Cone(bottom_radius=p.m2_csk_d * 0.5, top_radius=p.m2_clear_d * 0.5, height=csk_h + 0.02)
        )
        cover = cover - csk_cone

    # 8. 4x unobstructed horizontal vent slots cleanly above & below the central mount bar
    for dz in (-14.5, -10.5, 10.5, 14.5):
        with BuildPart() as sp:
            with BuildSketch(Plane.XZ):
                with Locations((0.0, cz + dz)):
                    SlotOverall(22.0, 2.0)
            extrude(amount=depth + 10.0, both=True)
        cover = cover - sp.part

    # 9. Symmetric BOOT / RST pinhole access (both left and right edges, 18.9 mm apart per size.png)
    for sx in (-1, 1):
        pin_x = sx * 23.40
        for dz in (-9.45, 9.45):
            ph = Pos(pin_x, cy, cz + dz) * Rot(90, 0, 0) * Cylinder(radius=1.5, height=depth + 2.0)
            cover = cover - ph

    return cover


def build_top_stand(p: MountParams) -> Part:
    """Bolted 15°-tilted top-of-machine stand (world coords, flat base on Z = 0, support-free)."""
    theta = math.radians(p.stand_tilt_deg)
    sin_t = math.sin(theta)
    cos_t = math.cos(theta)
    tan_t = math.tan(theta)
    z0 = p.stand_pod_rear_center_z

    def _local_to_world_yz(y_rel: float, z_rel: float) -> tuple[float, float]:
        # Matches Rot(-theta, 0, 0) about (0, 0, z0)
        return (y_rel * cos_t + z_rel * sin_t, z0 - y_rel * sin_t + z_rel * cos_t)

    # 1. Flat anti-tip base plate on Z = 0 (54.0 x 46.0 x 3.2 mm)
    base_d = p.stand_base_y_max - p.stand_base_y_min
    base_cy = 0.5 * (p.stand_base_y_min + p.stand_base_y_max)
    with BuildPart() as bp_base:
        with BuildSketch(Plane.XY):
            with Locations((0.0, base_cy)):
                RectangleRounded(p.stand_base_w, base_d, radius=p.stand_base_r)
        extrude(amount=p.stand_base_t)
    stand = bp_base.part
    try:
        top_edges = [
            e for e in stand.edges()
            if abs(e.bounding_box().min.Z - p.stand_base_t) < 0.05
            and abs(e.bounding_box().max.Z - p.stand_base_t) < 0.05
        ]
        if top_edges:
            stand = chamfer(top_edges, length=0.4)
    except Exception:
        pass

    # 2. Slanted 12° front spine wall (38.0 mm wide, clears corner M2 screws & BOOT/RST pinholes)
    y_f_top, z_f_top = _local_to_world_yz(p.stand_gap_y, p.stand_mount_z_half)
    y_r_top, z_r_top = _local_to_world_yz(p.stand_gap_y + p.stand_wall_t, p.stand_mount_z_half)
    z_embed = 1.1  # firmly merged into slim 2.20 mm base frame (Z = 0 .. 2.2)
    y_f_bot = y_f_top - (z_f_top - z_embed) * tan_t
    y_r_bot = y_r_top - (z_r_top - z_embed) * tan_t

    with BuildPart() as bp_spine:
        with BuildSketch(Plane.YZ.offset(-p.stand_wall_w * 0.5)):
            Polygon(
                (y_f_bot, z_embed),
                (y_r_bot, z_embed),
                (y_r_top, z_r_top),
                (y_f_top, z_f_top),
                align=None,
            )
        extrude(amount=p.stand_wall_w)
    stand = stand + bp_spine.part

    # 3. Slim twin rear stiffening gussets (|X| = 16.4..19.0 mm; 32.8 mm open center tool channel)
    fin_y_heel = p.stand_base_y_max - 2.2
    fin_x_in = p.stand_wall_w * 0.5 - p.stand_fin_t
    for side in (-1, 1):
        x0 = fin_x_in if side == 1 else -p.stand_wall_w * 0.5
        with BuildPart() as bp_fin:
            with BuildSketch(Plane.YZ.offset(x0)):
                Polygon(
                    (y_r_bot - 0.5, z_embed),
                    (fin_y_heel, z_embed),
                    (fin_y_heel, p.stand_base_t + 0.6),
                    (y_r_top, z_r_top),
                    (y_r_top - 0.6, z_r_top),
                    (y_r_bot - 0.5, z_embed),
                    align=None,
                )
            extrude(amount=p.stand_fin_t)
        stand = stand + bp_fin.part

    # 3b. Skeleton cutouts for >50% less filament (100% support-free, rounded internal corners):
    #     - Open rectangular base window (20.0 x 16.7 mm, R=3.5, Y = -14.5 .. +2.2)
    #     - Rounded 45° pointed arch through lower slanted spine (hips R=3.0, apex R=2.0)
    with BuildPart() as bp_base_cut:
        with BuildSketch(Plane.XY.offset(-1.0)):
            with Locations((0.0, -6.15)):
                RectangleRounded(20.0, 16.7, radius=3.5)
        extrude(amount=p.stand_base_t + 2.0)
    stand = stand - bp_base_cut.part

    with BuildPart() as bp_arch_cut:
        with BuildSketch(Plane.XZ.offset(10.0)) as sk_arch:  # Y = -10.0 .. +2.2
            Polygon(
                (-10.0, -1.0),
                (10.0, -1.0),
                (10.0, 11.5),
                (0.0, 21.5),
                (-10.0, 11.5),
                align=None,
            )
            hip_verts = [v for v in sk_arch.vertices() if abs(v.Z - 11.5) < 0.2 or abs(v.Y - 11.5) < 0.2]
            if hip_verts:
                fillet(hip_verts, radius=3.0)
            apex_verts = [v for v in sk_arch.vertices() if v.Z > 20.0 or v.Y > 20.0]
            if apex_verts:
                fillet(apex_verts, radius=2.0)
        extrude(amount=-12.2)
    stand = stand - bp_arch_cut.part

    # 4. 2x alignment pins on Z = cz (1.00 mm proud, 0.30 mm lead-in chamfer, merged into spine)
    loc = pod_to_world_loc(p)
    y_pin_back = p.cover_back_y + p.stand_gap_y + 0.50
    y_pin_tip = p.cover_back_y + p.stand_gap_y - p.stand_pin_len
    pin_len_total = y_pin_back - y_pin_tip
    pin_cy = 0.5 * (y_pin_back + y_pin_tip)
    cham_l = 0.30
    for sx in (-1, 1):
        px = sx * p.stand_pin_x
        body_len = pin_len_total - cham_l
        body_cy = y_pin_back - body_len * 0.5
        pin_body = (
            Pos(px, body_cy, p.pod_center_z)
            * Rot(90, 0, 0)
            * Cylinder(radius=p.stand_pin_d * 0.5, height=body_len)
        )
        pin_tip = (
            Pos(px, y_pin_tip + cham_l * 0.5, p.pod_center_z)
            * Rot(90, 0, 0)
            * Cone(
                bottom_radius=p.stand_pin_d * 0.5,
                top_radius=p.stand_pin_d * 0.5 - cham_l,
                height=cham_l,
            )
        )
        stand = stand + (loc * (pin_body + pin_tip))

    # 5. 2x M2 countersunk clearance holes through slanted spine along tilted normal
    y_spine_mid = p.cover_back_y + p.stand_gap_y + p.stand_wall_t * 0.5
    y_spine_rear = p.cover_back_y + p.stand_gap_y + p.stand_wall_t
    csk_h = (p.stand_screw_csk_d - p.stand_screw_clear_d) * 0.5
    for sx in (-1, 1):
        hx = sx * p.stand_screw_x
        thru = (
            Pos(hx, y_spine_mid, p.pod_center_z)
            * Rot(90, 0, 0)
            * Cylinder(radius=p.stand_screw_clear_d * 0.5, height=p.stand_wall_t + 2.0)
        )
        csk = (
            Pos(hx, y_spine_rear - csk_h * 0.5 + 0.01, p.pod_center_z)
            * Rot(90, 0, 0)
            * Cone(
                bottom_radius=p.stand_screw_csk_d * 0.5,
                top_radius=p.stand_screw_clear_d * 0.5,
                height=csk_h + 0.02,
            )
        )
        stand = stand - (loc * thru)
        stand = stand - (loc * csk)

    # 5b. Round upper left/right corners of spine & rear gussets to R = stand_top_corner_r
    cr = p.stand_top_corner_r
    hw = p.stand_wall_w * 0.5
    trim_y0 = p.cover_back_y - 0.5
    trim_y1 = p.cover_back_y + 12.0
    trim_d = trim_y1 - trim_y0
    trim_cy = 0.5 * (trim_y0 + trim_y1)
    z_top_local = p.pod_center_z + p.stand_mount_z_half
    for sx in (-1, 1):
        cx_arc = sx * (hw - cr)
        cz_arc = z_top_local - cr
        box_w = cr + 1.0
        box_h = cr + 1.0
        corner_box = Pos(cx_arc + sx * box_w * 0.5, trim_cy, cz_arc + box_h * 0.5) * Box(box_w, trim_d, box_h)
        keep_cyl = (
            Pos(cx_arc, trim_cy, cz_arc)
            * Rot(90, 0, 0)
            * Cylinder(radius=cr, height=trim_d + 1.0)
        )
        stand = stand - (loc * (corner_box - keep_cyl))

    # 5c. Soften outer rear edges of the twin gussets (stay above Z = 0 base contact)
    try:
        rear_edges = [
            e for e in stand.edges()
            if e.bounding_box().min.Z > p.stand_base_t + 0.5
            and e.bounding_box().max.Z > 22.0
            and abs(abs(e.bounding_box().center().X) - hw) < 0.2
            and e.bounding_box().center().Y > 3.5
        ]
        if rear_edges:
            stand = fillet(rear_edges, radius=0.8)
    except Exception:
        pass

    # 5d. Soften internal inside-L fillet where spine & gussets meet base top (Z = stand_base_t)
    try:
        base_junction = [
            e for e in stand.edges()
            if abs(e.bounding_box().min.Z - p.stand_base_t) < 0.08
            and abs(e.bounding_box().max.Z - p.stand_base_t) < 0.08
            and abs(e.bounding_box().center().Y) < 6.0
        ]
        if base_junction:
            stand = fillet(base_junction, radius=1.2)
    except Exception:
        pass

    # Clean trim at Z = 0 to guarantee dead-flat bottom bed contact
    bb = stand.bounding_box()
    if bb.min.Z < 0.0:
        stand = stand - (Pos(0.0, 0.0, -5.0) * Box(200.0, 200.0, 10.0))

    return stand


def orient_pod_for_print(part: Part) -> Part:
    """Orient front-face-down (-Y flat on Z=0) for seamless PEI bezel/cowl & 0 supports."""
    oriented = Rot(-90, 0, 0) * part
    bb = oriented.bounding_box()
    return Pos(-0.5 * (bb.min.X + bb.max.X), -0.5 * (bb.min.Y + bb.max.Y), -bb.min.Z) * oriented


def orient_cover_for_print(part: Part) -> Part:
    """Orient outer-face-down (+Y flat on Z=0, mount bar & standoff pads UP) for 0 supports."""
    oriented = Rot(-90, 0, 0) * part
    bb = oriented.bounding_box()
    return Pos(-0.5 * (bb.min.X + bb.max.X), -0.5 * (bb.min.Y + bb.max.Y), -bb.min.Z) * oriented


def orient_stand_for_print(part: Part) -> Part:
    """Already built base-down on Z = 0 (15° spine & 29° fins are 100% support-free)."""
    bb = part.bounding_box()
    return Pos(-0.5 * (bb.min.X + bb.max.X), -0.5 * (bb.min.Y + bb.max.Y), -bb.min.Z) * part
