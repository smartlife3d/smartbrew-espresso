"""3D reference mockups for B-Rep interference checks and Blender QA renders.

Waveshare ESP32-S3-Touch-LCD-2 (SKU: 29667) — Landscape, USB-C on LEFT (-X).
"""

from __future__ import annotations

from build123d import Box, BuildPart, BuildSketch, Compound, Cylinder, Locations, Part, Plane, Pos, RectangleRounded, Rot, extrude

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
    """Waveshare ESP32-S3-Touch-LCD-2 with cover glass, PCB, 4 standoffs, 2x 14-pin yellow headers, USB-C."""
    cz = p.pod_center_z
    glass_y0 = p.pod_front_y + p.front_bezel_t + 0.05

    glass = _rounded_plate_xz(0.0, glass_y0, glass_y0 + p.glass_t, cz, p.glass_w, p.glass_h, p.glass_r)
    pcb = _rounded_plate_xz(
        p.pcb_cx, glass_y0 + p.glass_t, glass_y0 + p.pcb_back_t, cz, p.pcb_w, p.pcb_h, p.pcb_r
    )

    children: list[Part] = [glass, pcb]

    # 4x brass standoffs (glass_front .. +9.70 mm)
    st_len = p.standoff_t - p.pcb_back_t
    st_cy = glass_y0 + p.pcb_back_t + st_len * 0.5
    for sx in (-1, 1):
        for sz in (-1, 1):
            st = (
                Pos(p.pcb_cx + sx * p.standoff_dx * 0.5, st_cy, cz + sz * p.standoff_dz * 0.5)
                * Rot(90, 0, 0)
                * Cylinder(radius=2.1, height=st_len)
            )
            children.append(st)

    # 2x pre-soldered 14-pin yellow header rows (glass_front .. +15.70 mm)
    hdr_len = p.header_pin_t - p.pcb_back_t
    hdr_cy = glass_y0 + p.pcb_back_t + hdr_len * 0.5
    for sz in (-1, 1):
        hdr = (
            Pos(p.pcb_cx, hdr_cy, cz + sz * p.header_dz * 0.5)
            * Box(p.header_row_w, hdr_len, 2.6)
        )
        children.append(hdr)

    # Left-edge USB-C receptacle (rear side of PCB, port face 2.63 mm inside glass left edge per size.png)
    usbc_y = glass_y0 + p.pcb_back_t + 1.6
    usbc_x_face = -p.glass_w * 0.5 + p.usbc_port_inset_from_glass
    usbc_len_x = 7.4
    usbc = Pos(usbc_x_face + usbc_len_x * 0.5, usbc_y, cz) * Box(usbc_len_x, 3.2, 9.0)
    children.append(usbc)

    return Compound(label="Waveshare_20_Display", children=children)


def build_usbc_90deg_mockup(p: MountParams) -> Compound:
    """90-degree USB-C adapter (11.0 mm ext, 12.8 mm W, 8.0 mm body T) exiting flush at rear cover."""
    cz = p.pod_center_z
    glass_y0 = p.pod_front_y + p.front_bezel_t + 0.05
    port_y = glass_y0 + p.pcb_back_t + 1.6
    usbc_x_face = -p.glass_w * 0.5 + p.usbc_port_inset_from_glass  # -26.77 mm

    # Plug neck extending left (-X) from port face
    neck_w = p.usbc_adapter_ext_x - p.usbc_adapter_t  # 3.00 mm (-26.77 .. -29.77 mm)
    neck = Pos(usbc_x_face - neck_w * 0.5, port_y, cz) * Box(neck_w, 2.8, 8.6)

    # Molded 90° body: 8.0 mm along X (-29.77 .. -37.77), 12.8 mm vertical (Z),
    # extending rearward in Y to cover_back_y (-2.55 mm) matching IMG_9768.HEIC.
    body_x_len = p.usbc_adapter_t
    body_x_c = usbc_x_face - neck_w - body_x_len * 0.5
    body_y_min = port_y - 3.0
    body_y_max = p.cover_back_y
    body_y_len = body_y_max - body_y_min
    body_y_c = 0.5 * (body_y_min + body_y_max)
    body = Pos(body_x_c, body_y_c, cz) * Box(body_x_len, body_y_len, p.usbc_adapter_w)

    # Cable exits straight rearward (+Y) above the Z = 0 Lelit front rim
    tail = (
        Pos(body_x_c, body_y_max + 10.0, cz)
        * Rot(90, 0, 0)
        * Cylinder(radius=2.4, height=20.0)
    )
    return Compound(label="USBC_90deg_Adapter", children=[neck, body, tail])


def build_lelit_top_mockup(p: MountParams) -> Part:
    """Flat matte-black top cup-warmer surface of the Lelit Elizabeth (top face at Z = 0.0)."""
    _ = p
    return Pos(0.0, 2.0, -2.0) * Box(160.0, 90.0, 4.0)
