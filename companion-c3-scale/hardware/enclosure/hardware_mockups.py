"""Parametric 3D solid mockups of every electronic module for collision QA and assembly STEP export."""

from build123d import (
    Align,
    Box,
    Compound,
    Cylinder,
    Location,
    Part,
    Rot,
    Solid,
)

from params import ScaleParams


def _box_at(cx: float, cy: float, z0: float, sx: float, sy: float, sz: float) -> Part:
    """Create a box centered at (cx, cy) in XY and spanning [z0, z0 + sz] in Z."""
    return Location((cx, cy, z0)) * Box(sx, sy, sz, align=(Align.CENTER, Align.CENTER, Align.MIN))


def make_load_cell_mockup(p: ScaleParams) -> Compound:
    """1 kg YZC-131 aluminum load cell bar (80 x 12.7 x 12.7 mm)."""
    z0 = p.lc_mount_z
    beam = _box_at(0.0, p.lc_y, z0, p.lc_length, p.lc_width, p.lc_height)
    # Represent the central silicone strain-gauge potting (~14 x 13.2 x 13.1 mm)
    silicone = _box_at(0.0, p.lc_y, z0 - 0.2, 14.0, p.lc_width + 0.5, p.lc_height + 0.4)
    # Cut the 4 mounting screw holes (2x M5 fixed +X, 2x M4 load -X) for visual clarity
    holes = []
    for hx in p.lc_fixed_hole_xs:
        holes.append(Location((hx, p.lc_y, z0)) * Cylinder(2.5, p.lc_height, align=(Align.CENTER, Align.CENTER, Align.MIN)))
    for hx in p.lc_load_hole_xs:
        holes.append(Location((hx, p.lc_y, z0)) * Cylinder(2.0, p.lc_height, align=(Align.CENTER, Align.CENTER, Align.MIN)))
    body = (beam + silicone) - Compound(children=holes)
    body.label = "LoadCell_1kg_YZC131"
    return body


def make_battery_module_mockup(p: ScaleParams) -> Compound:
    """AETHER LI-M-1P-D 18650 module rotated 90° (vertical PCB, -Y USB-C & caps, +Y asymmetric holder)."""
    z_pcb = p.bat_pcb_z_min
    z_mid = z_pcb + p.bat_pcb_w * 0.5  # 12.6 mm
    y_pcb_front = p.bat_y - p.bat_pcb_t * 0.5  # component side (-Y)
    y_pcb_back = p.bat_y + p.bat_pcb_t * 0.5   # 18650 holder side (+Y)

    # Vertical PCB (89.0 x 1.6 x 22.0 mm) shifted by bat_x_offset (-0.5 -> -45.0 .. +44.0)
    pcb = _box_at(p.bat_x_offset, p.bat_y, z_pcb, p.bat_pcb_l, p.bat_pcb_t, p.bat_pcb_w)

    # Component-side (-Y) SMDs + 2 tall electrolytic capacitors (C3, C5 ~6.5 mm tall)
    smd_under = _box_at(p.bat_x_offset, y_pcb_front - 1.25, z_pcb + 2.25, 74.0, 2.5, 17.5)
    cap_c3 = (
        Location((p.bat_x_offset - 24.0, y_pcb_front, z_pcb + 6.5))
        * Rot(90, 0, 0)
        * Cylinder(3.3, 6.5, align=(Align.CENTER, Align.CENTER, Align.MIN))
    )
    cap_c5 = (
        Location((p.bat_x_offset + 28.0, y_pcb_front, z_pcb + 6.5))
        * Rot(90, 0, 0)
        * Cylinder(3.3, 6.5, align=(Align.CENTER, Align.CENTER, Align.MIN))
    )

    # Vertical USB-C port on -Y component face overhanging 2.0 mm past -X PCB edge
    usbc_x_min = p.bat_x_offset - p.bat_pcb_l * 0.5 - 2.0  # -47.0 mm
    usbc = _box_at(usbc_x_min + 3.75, y_pcb_front - 1.6, z_mid - 4.5, 7.5, 3.2, 9.0)

    # Rearward (+Y) asymmetric 18650 holder (79 mm long, biased toward +X -> -36.0 .. +43.0) + 18650 cell
    holder = _box_at(3.5, y_pcb_back + 10.2, z_mid - 10.2, 79.0, 20.4, 20.4)
    cell = (
        Location((3.5, y_pcb_back + 11.0, z_mid))
        * Rot(0, 90, 0)
        * Cylinder(9.15, 65.0, align=(Align.CENTER, Align.CENTER, Align.CENTER))
    )

    fused = pcb + smd_under + cap_c3 + cap_c5 + usbc + holder + cell
    comp = Compound(children=[fused])
    comp.label = "Battery_18650_Module"
    return comp


def make_c3_mini_mockup(p: ScaleParams) -> Compound:
    """ESP32-C3 SuperMini (22.52 x 18.0 x 1.6 mm) + USB-C overhanging -X."""
    cx = p.c3_x_min + p.c3_l * 0.5
    z_pcb = p.c3_rail_z
    pcb = _box_at(cx, p.c3_y, z_pcb, p.c3_l, p.c3_w, p.c3_t)
    # USB-C overhangs 1.5 mm past -X PCB edge
    usbc = _box_at(p.c3_x_min + 2.25, p.c3_y, z_pcb + p.c3_t, 7.5, 9.0, 3.2)
    # Ceramic antenna at +X edge
    ant = _box_at(p.c3_x_min + p.c3_l - 1.5, p.c3_y, z_pcb + p.c3_t, 3.0, 5.2, 1.2)
    # QFN IC + buttons
    ic = _box_at(cx + 2.0, p.c3_y, z_pcb + p.c3_t, 5.0, 5.0, 0.9)
    comp = Compound(children=[pcb, usbc, ant, ic])
    comp.label = "ESP32_C3_SuperMini"
    return comp


def make_hx711_mockup(p: ScaleParams) -> Compound:
    """XFW-HX711 ADC module (24.5 x 16.0 x 1.6 mm PCB + IC)."""
    cx = p.hx_x_min + p.hx_l * 0.5
    z_pcb = p.hx_rail_z
    pcb = _box_at(cx, p.hx_y, z_pcb, p.hx_l, p.hx_w, p.hx_t)
    ic = _box_at(cx, p.hx_y, z_pcb + p.hx_t, 10.5, 6.2, 2.0)
    comp = Compound(children=[pcb, ic])
    comp.label = "HX711_ADC"
    return comp


def make_switch_mockup(p: ScaleParams) -> Compound:
    """SUNGMUN-21 right-angle slide power switch (11.1 x 5.0 x 2.8 body + shoulder + thumb knob)."""
    cx = p.sw_wall_thin_x - p.sw_body_d * 0.5
    body_h = 2.8
    z0 = p.sw_center_z - body_h * 0.5
    body = _box_at(cx, p.sw_y, z0, p.sw_body_d, p.sw_body_l, body_h)
    # Red slider shoulder (0.75 mm thick x 9.4 mm wide x 2.4 mm tall)
    shoulder = _box_at(
        p.sw_wall_thin_x + 0.375,
        p.sw_y - p.sw_travel * 0.5,
        p.sw_center_z - 1.2,
        0.75,
        9.4,
        2.4,
    )
    # Red thumb knob (0.65 mm protruding x 2.4 mm wide x 2.0 mm tall)
    knob = _box_at(
        p.sw_wall_thin_x + 0.75 + 0.325,
        p.sw_y - p.sw_travel * 0.5,
        p.sw_center_z - 1.0,
        0.65,
        2.4,
        2.0,
    )
    # 3 bent solder pins bending downward (-Z) from the inner-bottom edge of switch body
    pins = []
    for i in (-1, 0, 1):
        pins.append(
            _box_at(
                p.sw_wall_thin_x - p.sw_body_d - 0.2,
                p.sw_y + i * 2.54,
                z0 - 3.5,
                0.54,
                0.4,
                3.5,
            )
        )
    comp = Compound(children=[body, shoulder, knob] + pins)
    comp.label = "PowerSwitch_SUNGMUN21"
    return comp


def make_oled_mockup(p: ScaleParams) -> Compound:
    """0.91 inch 128x32 SSD1306 I2C OLED module."""
    y0 = p.oled_y_min + p.oled_y_shift
    cy = y0 + p.oled_pcb_w * 0.5
    cx = p.oled_x_min + p.oled_pcb_l * 0.5

    # Glass panel sits against oled_glass_seat_z (Z = 28.8 .. 30.0)
    z_glass = p.oled_glass_seat_z - p.oled_glass_t
    glass = _box_at(p.oled_x_min + 5.0 + 15.0, cy, z_glass, 30.0, 11.5, p.oled_glass_t)

    # PCB sits directly beneath glass (Z = 27.6 .. 28.8)
    z_pcb = z_glass - p.oled_pcb_t
    pcb = _box_at(cx, cy, z_pcb, p.oled_pcb_l, p.oled_pcb_w, p.oled_pcb_t)

    # 4 underside header pins (if straight pins used, 6.0 mm below PCB -> Z = 21.6 .. 27.6)
    pins = []
    pin_x = p.oled_x_min + 1.50
    for i in range(4):
        pin_y = y0 + 2.19 + i * 2.54
        pins.append(_box_at(pin_x, pin_y, z_pcb - 6.0, 0.64, 0.64, 6.0))

    comp = Compound(children=[glass, pcb] + pins)
    comp.label = "OLED_091_SSD1306"
    return comp


def make_touch_mockup(p: ScaleParams) -> Compound:
    """Selected capacitive touch module (HW-763 mini or blue 24x24)."""
    z_top = p.bezel_top_z - p.touch_membrane_t  # pressed cleanly against 0.8 mm membrane
    if p.touch_option == "hw763":
        pcb = _box_at(p.hw763_x_center, p.hw763_y_center, z_top - p.hw763_t, p.hw763_l, p.hw763_w, p.hw763_t)
        smd = _box_at(p.hw763_x_center, p.hw763_y_center, z_top - p.hw763_t - 1.2, 10.0, 8.0, 1.2)
        comp = Compound(children=[pcb, smd])
        comp.label = "Touch_HW763"
        return comp
    else:
        pcb = _box_at(p.blue_x_center, p.blue_y_center, z_top - p.blue_t, p.blue_l, p.blue_w, p.blue_t)
        smd = _box_at(p.blue_x_center, p.blue_y_center - 5.0, z_top - p.blue_t - 2.0, 14.0, 8.0, 2.0)
        comp = Compound(children=[pcb, smd])
        comp.label = "Touch_Blue24x24"
        return comp


def build_all_mockups(p: ScaleParams) -> dict[str, Compound]:
    """Return a dict of all positioned hardware module mockups."""
    items = [
        make_load_cell_mockup(p),
        make_battery_module_mockup(p),
        make_c3_mini_mockup(p),
        make_hx711_mockup(p),
        make_switch_mockup(p),
        make_oled_mockup(p),
        make_touch_mockup(p),
    ]
    return {item.label: item for item in items}
