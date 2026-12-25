"""3D reference mockups for B-Rep interference checks and Blender QA renders."""

from __future__ import annotations

from build123d import Box, Compound, Cylinder, Part, Pos, Rot

from params import MountParams


def build_display_mockup(p: MountParams) -> Compound:
    """Waveshare ESP32-S3-Touch-LCD-1.46 (SKU: 29565), stepped back (10.02 right / 12.20 left)."""
    cz = p.pod_center_z
    glass_front_y = p.pod_front_y + p.front_bezel_t + 0.05
    glass_center_y = glass_front_y + p.glass_t * 0.5

    glass = (
        Pos(0.0, glass_center_y, cz)
        * Rot(90, 0, 0)
        * Cylinder(radius=p.glass_dia * 0.5, height=p.glass_t)
    )

    # Full-diameter body extending to right_side_t (10.02 mm from glass front)
    base_len = p.right_side_t - p.glass_t
    base_center_y = glass_front_y + p.glass_t + base_len * 0.5
    base_body = (
        Pos(0.0, base_center_y, cz)
        * Rot(90, 0, 0)
        * Cylinder(radius=p.glass_dia * 0.5, height=base_len)
    )

    # Taller pin-header step on the left (+X from back view) half only (10.02 .. 12.20 mm)
    step_len = p.board_stack_t - p.right_side_t
    step_center_y = glass_front_y + p.right_side_t + step_len * 0.5
    step_cyl = (
        Pos(0.0, step_center_y, cz)
        * Rot(90, 0, 0)
        * Cylinder(radius=p.pcb_dia * 0.5, height=step_len)
    )
    left_mask = Pos(0.5 + p.pcb_dia * 0.5, step_center_y, cz) * Box(p.pcb_dia, step_len + 1.0, p.pcb_dia + 2.0)
    left_header_step = step_cyl & left_mask

    # Top USB-C receptacle (12 o'clock)
    receptacle_y = glass_front_y + p.glass_t + 2.6
    receptacle_z = cz + p.pcb_dia * 0.5 + 0.6
    usbc_port = Pos(0.0, receptacle_y, receptacle_z) * Box(9.0, 3.2, 5.2)

    return Compound(label="Waveshare_146_Display", children=[glass, base_body, left_header_step, usbc_port])


def build_usbc_90deg_mockup(p: MountParams) -> Compound:
    """90-degree USB-C adapter (12 mm extension above display top), exiting rearward above rim."""
    cz = p.pod_center_z
    glass_front_y = p.pod_front_y + p.front_bezel_t + 0.05
    port_y = glass_front_y + p.glass_t + 2.6
    z_disp_top = cz + p.glass_dia * 0.5

    neck_h = 3.5
    neck = Pos(0.0, port_y, z_disp_top + neck_h * 0.5) * Box(8.6, 2.8, neck_h)

    # Compact 90° molded body (user-measured 12.8 mm wide, 12.0 mm extension above display top)
    body_h = 8.5
    body_z_bot = z_disp_top + neck_h
    body = Pos(0.0, port_y + 2.0, body_z_bot + body_h * 0.5) * Box(p.usbc_adapter_w, 8.0, body_h)

    # Cable exits straight rearward (+Y) above the Lelit rim (Z = 0)
    tail_z = z_disp_top + 7.75
    tail = (
        Pos(0.0, port_y + 16.0, tail_z)
        * Rot(90, 0, 0)
        * Cylinder(radius=2.4, height=22.0)
    )

    return Compound(label="USBC_90deg_Adapter", children=[neck, body, tail])


def build_lelit_rim_mockup(p: MountParams) -> Part:
    """Exact measured matte-black Lelit Elizabeth front lip (2.2 mm thick x 7.8 mm max height)."""
    width = 110.0
    # Upper lip flange gripping region: Y = 0 .. rim_width (2.20), Z = -rim_height (-7.80) .. 0
    lip = Pos(0.0, p.rim_width * 0.5, -p.rim_height * 0.5) * Box(width, p.rim_width, p.rim_height)
    # Recessed cup-warmer tray floor extending rearward below the lip
    tray_d = 46.0
    tray_floor = Pos(0.0, p.rim_width + tray_d * 0.5, -(p.rim_height + 0.8)) * Box(width, tray_d, 1.6)
    # Lower front face wall below the hook jaw
    lower_wall = Pos(0.0, p.rim_width * 0.5, -(p.rim_height + 28.0)) * Box(width, p.rim_width, 56.0)
    return lip + tray_floor + lower_wall
