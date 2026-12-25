"""Parametric dimensions and configuration for the Companion C3 Scale enclosure.

All dimensions are in millimeters (mm).
Coordinate convention across the entire assembly:
  - X = 0 is centered left-to-right (-X = left/USB-C side, +X = right/power-switch side)
  - Y = 0 is the front outer wall (+Y = toward rear battery bay)
  - Z = 0 is the bottom exterior face of the base chassis (+Z = upward)
"""

from dataclasses import dataclass
from typing import Literal

TouchOption = Literal["hw763", "blue_24x24"]


@dataclass
class ScaleParams:
    # ------------------------------------------------------------------
    # Selectable variants & feature toggles
    # ------------------------------------------------------------------
    touch_option: TouchOption = "hw763"
    expose_c3_usbc: bool = True
    include_pan_ring: bool = True
    include_port_labels: bool = True

    # ------------------------------------------------------------------
    # Outer enclosure envelope (low-profile 27.5 mm, cup-base footprint)
    # ------------------------------------------------------------------
    width: float = 102.0
    base_pan_zone_depth: float = 84.5  # pan_gap (1.5) + pan_depth (83.0)
    height: float = 27.5
    corner_radius: float = 8.0
    wall_thickness: float = 2.2
    floor_thickness: float = 2.2

    # Front bezel & weighing pan split
    bezel_depth_hw763: float = 21.5
    bezel_depth_blue: float = 31.5
    pan_bezel_gap: float = 1.5
    bezel_top_z: float = 26.0
    bezel_skirt_bottom_z: float = 24.0
    bezel_roof_thickness: float = 2.0

    # Weighing bay wall & drip skirt clearances
    chassis_weighing_wall_z: float = 21.3
    splash_dam_top_z: float = 23.8
    splash_dam_thickness: float = 1.2
    splash_dam_radial_gap: float = 1.1
    pan_top_z: float = 27.5
    pan_thickness: float = 2.2
    pan_skirt_bottom_z: float = 22.8
    pan_skirt_thickness: float = 1.4
    pan_front_corner_r: float = 3.0

    # ------------------------------------------------------------------
    # Print tolerances & fastener specs
    # ------------------------------------------------------------------
    pcb_xy_clearance: float = 0.25  # per side -> +0.5 mm pocket width/length
    m17_pilot_d: float = 1.45       # M1.7x6 self-tapping pilot hole
    m17_clearance_d: float = 2.05   # M1.7 clearance hole in retainers
    m17_boss_od: float = 4.4

    m3_pilot_d: float = 2.75        # M3x12 self-tapping pilot hole
    m3_clearance_d: float = 3.4     # M3 clearance hole
    m3_head_cb_d: float = 6.4       # M3 socket/pan head counterbore
    m3_boss_od: float = 8.4

    # Load cell bolts (YZC-131: top/load end uses M5, bottom/fixed end accepts M4 or M5)
    pan_lc_clearance_d: float = 5.4
    pan_lc_cb_d: float = 10.6
    pan_lc_cb_depth: float = 3.2    # + 2.6 mm 45° cone = 5.8 mm (fits M5 flat-head & socket)

    m5_clearance_d: float = 5.3     # Base fixed-end holes (fits M4 & M5 bolts)
    m5_head_cb_d: float = 9.2

    # ------------------------------------------------------------------
    # Front bezel mounting columns (2x M3x12 from underneath)
    # ------------------------------------------------------------------
    bezel_mount_x: float = 44.0
    bezel_base_col_top_z: float = 14.0
    bezel_cb_depth_z: float = 9.5   # 9.5mm CB + 1.5mm 45° cone -> 3.0mm flange to 14.0

    # ------------------------------------------------------------------
    # 1 kg Load Cell (YZC-131: 80 x 12.7 x 12.7 mm)
    # ------------------------------------------------------------------
    lc_length: float = 80.0
    lc_width: float = 12.7
    lc_height: float = 12.7
    lc_base_y_offset: float = 61.0  # when touch_option == "hw763"
    lc_fixed_hole_xs: tuple[float, float] = (20.0, 35.0)   # fixed end (+X)
    lc_load_hole_xs: tuple[float, float] = (-35.0, -20.0)  # load end (-X, M5)
    lc_mount_z: float = 5.6         # 3.4 mm deflection clearance above floor (2.2)
    lc_boss_x_min: float = 14.0
    lc_boss_x_max: float = 40.5
    lc_boss_width: float = 15.0
    lc_pedestal_x_min: float = -40.5
    lc_pedestal_x_max: float = -14.5
    lc_pedestal_width: float = 16.0

    # ------------------------------------------------------------------
    # 18650 Battery Module (AETHER LI-M-1P-D: 89 x 22 x 1.6 mm PCB, rotated 90° vertical)
    # ------------------------------------------------------------------
    bat_pcb_l: float = 89.0
    bat_pcb_w: float = 22.0         # vertical height when rotated 90°
    bat_pcb_t: float = 1.6          # thickness along Y
    bat_x_offset: float = -0.5      # PCB X = -45.0 .. +44.0 (2mm USB-C overhang clears -47.3 dam)
    bat_base_y_center: float = 79.8 # PCB Y = 79.0 .. 80.6 (+ y_shift), 5.15mm clear of load cell
    bat_pcb_z_min: float = 1.6      # sits in 0.6 mm floor slot (Z = 1.6 .. 23.6)
    bat_usbc_y_offset: float = -2.4 # USB-C sits on -Y component face (Y = bat_y - 2.4)
    bat_usbc_cut_w: float = 7.6     # vertical pill: 7.6 wide (Y) x 12.6 tall (Z)
    bat_usbc_cut_h: float = 12.6
    bat_usbc_cut_z: float = 12.6
    bat_post_left_x: float = -41.5  # behind bare -X PCB end (+Y)
    bat_post_right_x: float = 42.0  # in front of bare +X PCB end (-Y, clears holder & C5 cap)
    bat_post_y_off: float = 6.7     # distance from bat_y (+6.7 left, -6.7 right)
    bat_post_top_z: float = 21.6    # 2.0 mm clamp reaches Z=23.6 (flush with PCB top)
    bat_post_od: float = 5.8

    # ------------------------------------------------------------------
    # ESP32-C3 SuperMini (22.52 x 18.0 x 1.6 mm)
    # ------------------------------------------------------------------
    c3_l: float = 22.52
    c3_w: float = 18.0
    c3_t: float = 1.6
    c3_x_min: float = -48.2
    c3_base_y_center: float = 35.0
    c3_rail_z: float = 4.2
    c3_usbc_cut_w: float = 11.6
    c3_usbc_cut_h: float = 6.4
    c3_usbc_cut_z: float = 7.4

    # ------------------------------------------------------------------
    # XFW-HX711 ADC (24.5 x 16.0 x 1.6 mm)
    # ------------------------------------------------------------------
    hx_l: float = 24.5
    hx_w: float = 16.0
    hx_t: float = 1.6
    hx_x_min: float = 8.0
    hx_base_y_center: float = 35.0
    hx_rail_z: float = 4.2

    # ------------------------------------------------------------------
    # Power Switch (SUNGMUN-21 right-angle slide switch)
    # ------------------------------------------------------------------
    sw_body_l: float = 11.1         # slide axis along Y
    sw_body_d: float = 5.0          # depth along X
    sw_body_h: float = 3.0          # tight Z pocket for 2.8 mm blue body
    sw_knob_protrude: float = 1.4
    sw_travel: float = 1.6
    sw_base_y_center: float = 35.0
    sw_center_z: float = 12.5
    sw_wall_thin_x: float = 49.2    # blue body front face (44.2 .. 49.2)
    sw_shoulder_depth: float = 0.8  # 0.8 mm sweep pocket for 0.75 mm red shoulder (49.2 .. 50.0)
    sw_slot_w: float = 5.2          # tight thumb-knob slot through 50.0 .. 51.0 wall
    sw_slot_h: float = 2.2
    sw_recess_w: float = 12.0
    sw_recess_h: float = 5.6
    sw_recess_depth: float = 0.5

    # ------------------------------------------------------------------
    # 0.91" OLED (SSD1306 128x32: 38.0 x 12.0 x 1.2 mm PCB)
    # ------------------------------------------------------------------
    oled_pcb_l: float = 38.0
    oled_pcb_w: float = 12.0
    oled_pcb_t: float = 1.2
    oled_glass_t: float = 1.2
    oled_active_x_off: float = 7.10   # from left (pin) edge of PCB
    oled_active_w: float = 22.38
    oled_active_y_from_top: float = 2.16
    oled_active_h: float = 5.52
    oled_x_min: float = -34.5
    oled_y_min: float = 4.0
    oled_window_margin: float = 0.8   # per-side opening expansion
    oled_glass_seat_z: float = 25.0   # 1.0 mm top bezel thickness above glass

    # ------------------------------------------------------------------
    # Touch Module Option 1: Red mini HW-763 (14.2 x 10.9 mm)
    # Touch Module Option 2: Blue 24x24 (23.8 x 24.2 mm)
    # ------------------------------------------------------------------
    hw763_l: float = 14.2
    hw763_w: float = 10.9
    hw763_t: float = 1.6
    hw763_x_center: float = 22.6
    hw763_y_center: float = 10.0

    blue_l: float = 23.8
    blue_w: float = 24.2
    blue_t: float = 1.6
    blue_x_center: float = 22.6
    blue_y_center: float = 15.75

    touch_membrane_t: float = 0.8     # solid capacitive sensing wall above pad

    # ------------------------------------------------------------------
    # Derived properties
    # ------------------------------------------------------------------
    @property
    def bezel_depth(self) -> float:
        return self.bezel_depth_blue if self.touch_option == "blue_24x24" else self.bezel_depth_hw763

    @property
    def y_shift(self) -> float:
        return self.bezel_depth - self.bezel_depth_hw763

    @property
    def depth(self) -> float:
        return self.bezel_depth + self.base_pan_zone_depth

    @property
    def pan_y_min(self) -> float:
        return self.bezel_depth + self.pan_bezel_gap

    @property
    def pan_y_max(self) -> float:
        return self.depth

    @property
    def bezel_mount_y(self) -> float:
        return self.bezel_depth * 0.5 - 0.25

    @property
    def lc_y(self) -> float:
        return self.lc_base_y_offset + self.y_shift

    @property
    def bat_y(self) -> float:
        return self.bat_base_y_center + self.y_shift

    @property
    def bat_usbc_y(self) -> float:
        return self.bat_y + self.bat_usbc_y_offset

    @property
    def c3_y(self) -> float:
        return self.c3_base_y_center + self.y_shift

    @property
    def hx_y(self) -> float:
        return self.hx_base_y_center + self.y_shift

    @property
    def sw_y(self) -> float:
        return self.sw_base_y_center + self.y_shift

    @property
    def oled_y_shift(self) -> float:
        return (self.bezel_depth - 21.5) * 0.5

    @property
    def inner_x_half(self) -> float:
        return self.width * 0.5 - self.wall_thickness

    @property
    def inner_y_min(self) -> float:
        return self.wall_thickness

    @property
    def inner_y_max(self) -> float:
        return self.depth - self.wall_thickness
