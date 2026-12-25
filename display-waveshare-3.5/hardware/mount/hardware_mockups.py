"""3D reference mockups for B-Rep interference checks and Blender QA renders.

Waveshare ESP32-S3-Touch-LCD-3.5B (bare board) — Landscape, USB-C on RIGHT (+X).
"""

from __future__ import annotations

from build123d import (
    Box,
    BuildPart,
    BuildSketch,
    Compound,
    Cylinder,
    Locations,
    Part,
    Plane,
    Pos,
    RectangleRounded,
    Rot,
    extrude,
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


def build_display_mockup(p: MountParams) -> Compound:
    """Waveshare 3.5B with glass, PCB, 4x brass standoffs, 2x16 header, optional camera, TF, switches & USB-C."""
    cz = p.pod_center_z
    glass_y0 = p.pod_front_y + p.front_bezel_t + 0.05

    glass = _rounded_plate_xz(0.0, glass_y0, glass_y0 + p.glass_t, cz, p.glass_w, p.glass_h, p.glass_r)
    pcb = _rounded_plate_xz(
        p.pcb_cx, glass_y0 + p.glass_t, glass_y0 + p.pcb_back_t, cz, p.pcb_w, p.pcb_h, p.pcb_r
    )

    children: list[Part] = [glass, pcb]

    # 4x brass M2 standoffs (SMTSO-M2X4-4ET: glass_front + 7.50 .. +11.50 mm)
    st_len = p.standoff_t - p.pcb_back_t
    st_cy = glass_y0 + p.pcb_back_t + st_len * 0.5
    for sx in (-1, 1):
        for sz in (-1, 1):
            st = (
                Pos(p.pcb_cx + sx * p.standoff_dx * 0.5, st_cy, cz + sz * p.standoff_dz * 0.5)
                * Rot(90, 0, 0)
                * Cylinder(radius=p.standoff_od * 0.5, height=st_len)
            )
            children.append(st)

    # 2x16 female header along bottom edge (glass_front + 7.50 .. +12.60 mm)
    hdr_len = p.header_t - p.pcb_back_t
    hdr_cy = glass_y0 + p.pcb_back_t + hdr_len * 0.5
    hdr = Pos(0.0, hdr_cy, cz + p.header_cz_off) * Box(p.header_w, hdr_len, p.header_h)
    children.append(hdr)

    # Optional OV5640 camera keepout (glass_front + 7.70 .. +13.40 mm)
    cam_len = p.camera_t - p.camera_front_offset
    cam_cy = glass_y0 + p.camera_front_offset + cam_len * 0.5
    cam_cx = 0.5 * (p.camera_x_min + p.camera_x_max)
    cam_w = p.camera_x_max - p.camera_x_min
    cam = Pos(cam_cx, cam_cy, cz) * Box(cam_w, cam_len, p.camera_h)
    children.append(cam)

    # Top-left MicroSD socket keepout
    tf_len = p.tf_back_offset - p.tf_front_offset
    tf_cy = glass_y0 + p.tf_front_offset + tf_len * 0.5
    tf_cx = 0.5 * (p.tf_x_min + p.tf_x_max)
    tf_cz = cz + 0.5 * (p.tf_z_min_off + p.tf_z_max_off)
    tf = Pos(tf_cx, tf_cy, tf_cz) * Box(
        p.tf_x_max - p.tf_x_min, tf_len, p.tf_z_max_off - p.tf_z_min_off
    )
    children.append(tf)

    # 3x top-edge tactile switches (PWR, RESET, BOOT)
    sw_y = glass_y0 + p.switch_depth_from_glass
    sw_cz = cz + 0.5 * (p.switch_z_min_off + p.switch_z_max_off)
    sw_h = p.switch_z_max_off - p.switch_z_min_off
    for sx in p.switch_xs:
        children.append(Pos(sx, sw_y, sw_cz) * Box(4.55, 2.20, sw_h))

    # Right-edge (+X) USB-C receptacle (port face at +40.01 mm, 6.21 mm inside glass edge)
    usbc_y = glass_y0 + p.usbc_depth_from_glass
    usbc_x_face = p.glass_w * 0.5 - p.usbc_port_inset_from_glass
    usbc_len_x = 7.60
    usbc = Pos(usbc_x_face - usbc_len_x * 0.5, usbc_y, cz) * Box(usbc_len_x, 3.20, 9.00)
    children.append(usbc)

    return Compound(label="Waveshare_35B_Display", children=children)


def build_usbc_90deg_mockup(p: MountParams) -> Compound:
    """90-degree USB-C adapter (11.0 mm ext right, 12.8 mm W, 8.0 mm body T) exiting flush at rear cover."""
    cz = p.pod_center_z
    glass_y0 = p.pod_front_y + p.front_bezel_t + 0.05
    port_y = glass_y0 + p.usbc_depth_from_glass
    usbc_x_face = p.glass_w * 0.5 - p.usbc_port_inset_from_glass  # +40.01 mm

    # Plug neck extending right (+X) from port face
    neck_w = p.usbc_adapter_ext_x - p.usbc_adapter_t  # 3.00 mm (+40.01 .. +43.01 mm)
    neck = Pos(usbc_x_face + neck_w * 0.5, port_y, cz) * Box(neck_w, 2.80, 8.60)

    # Molded 90° body: 8.0 mm along X (+43.01 .. +51.01), 12.8 mm vertical (Z),
    # extending rearward in Y to cover_back_y (-2.55 mm).
    body_x_len = p.usbc_adapter_t
    body_x_c = usbc_x_face + neck_w + body_x_len * 0.5
    body_y_min = port_y - 3.00
    body_y_max = p.cover_back_y
    body_y_len = body_y_max - body_y_min
    body_y_c = 0.5 * (body_y_min + body_y_max)
    body = Pos(body_x_c, body_y_c, cz) * Box(body_x_len, body_y_len, p.usbc_adapter_w)

    # Cable exits straight rearward (+Y) well above the Z = 0 Lelit top surface
    tail = (
        Pos(body_x_c, body_y_max + 12.0, cz)
        * Rot(90, 0, 0)
        * Cylinder(radius=2.40, height=24.0)
    )
    return Compound(label="USBC_90deg_Adapter", children=[neck, body, tail])


def build_usbc_straight_mockup(p: MountParams) -> Compound:
    """Direct straight USB-C cable plugged straight into the +X side port."""
    cz = p.pod_center_z
    glass_y0 = p.pod_front_y + p.front_bezel_t + 0.05
    port_y = glass_y0 + p.usbc_depth_from_glass
    usbc_x_face = p.glass_w * 0.5 - p.usbc_port_inset_from_glass  # +40.01 mm

    with BuildPart() as bp_body:
        with BuildSketch(Plane.YZ.offset(usbc_x_face)):
            with Locations((port_y, cz)):
                RectangleRounded(p.usbc_straight_t, p.usbc_straight_w, radius=p.usbc_straight_r)
        extrude(amount=p.usbc_straight_len)
    body = bp_body.part

    tail_len = 24.0
    tail = (
        Pos(usbc_x_face + p.usbc_straight_len + tail_len * 0.5, port_y, cz)
        * Rot(0, 90, 0)
        * Cylinder(radius=2.40, height=tail_len)
    )
    return Compound(label="USBC_Straight_Cable", children=[body, tail])


def build_lelit_top_mockup(p: MountParams) -> Part:
    """Flat matte-black top cup-warmer surface of the Lelit Elizabeth (top face at Z = 0.0)."""
    _ = p
    return Pos(0.0, 2.0, -2.0) * Box(200.0, 110.0, 4.0)
