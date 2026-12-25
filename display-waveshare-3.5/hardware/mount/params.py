"""Parametric dimensions for the Waveshare 3.5B Landscape slim Lelit Elizabeth case & stand.

Verified from official Waveshare ESP32-S3-Touch-LCD-3.5B mechanical drawing
(ESP32-S3-Touch-LCD-3.5B.pdf), official 3D STEP model (ESP32-S3-Touch-LCD-3_5B.stp),
and repo photo docs/images/display-waveshare-3.5.jpg.
All dimensions are in millimeters (mm).

Coordinate convention across the pod-local assembly (DEFAULT: LANDSCAPE, USB-C on RIGHT):
  - X = 0 is centered left-to-right on the 92.44 mm cover glass (+X = USB-C right, -X = left)
  - Y = -Y forward (front glass), +Y rearward (PCB & components)
  - Z = pod_center_z is centered vertically (top +Z = PWR/RST/BOOT & TF, bottom -Z = 2x16 header)
Mapped to world coords via pod_to_world_loc(): rear cover center at (0, 0, 42.00) tilted 12° back.
"""

from dataclasses import dataclass


@dataclass
class MountParams:
    # ------------------------------------------------------------------
    # Waveshare ESP32-S3-Touch-LCD-3.5B — Landscape, USB-C RIGHT (+X)
    # ------------------------------------------------------------------
    glass_w: float = 92.44             # full outer cover-glass width (landscape)
    glass_h: float = 61.00             # full outer cover-glass height (landscape)
    glass_r: float = 6.00              # cover-glass corner radius
    glass_t: float = 1.10              # front cover-glass thickness

    active_w: float = 73.44            # active LCD opening width (landscape)
    active_h: float = 48.96            # active LCD opening height (landscape)
    left_bezel_w: float = 9.50         # left glass bezel margin (symmetric)
    right_bezel_w: float = 9.50        # right glass bezel margin (symmetric)

    pcb_w: float = 78.02               # rear PCB width
    pcb_h: float = 54.52               # rear PCB height
    pcb_r: float = 3.00                # rear PCB corner radius
    pcb_cx: float = 0.00               # PCB centered horizontally behind glass

    pcb_back_t: float = 7.50           # glass front to PCB rear face
    standoff_t: float = 11.50          # glass front to 4x brass M2 standoff rear face
    header_t: float = 12.60            # glass front to 2x16 female header rear face
    camera_t: float = 13.40            # glass front to optional OV5640 camera module rear face

    standoff_dx: float = 72.00         # horizontal spacing of 4x M2 brass standoffs (±36.00)
    standoff_dz: float = 48.50         # vertical spacing of 4x M2 brass standoffs (cz ± 24.25)
    standoff_od: float = 4.00          # SMTSO-M2X4-4ET outer diameter

    # 2x16 female header along bottom edge (-Z), centered at X = 0
    header_w: float = 41.20            # X = -20.60 .. +20.60
    header_h: float = 6.60             # Z = cz - 26.29 .. cz - 19.69
    header_cz_off: float = -22.99

    # Optional OV5640 camera keepout (CAMER in STEP)
    camera_x_min: float = -15.90
    camera_x_max: float = 4.60
    camera_h: float = 12.60            # Z = cz ± 6.30
    camera_front_offset: float = 7.70  # glass front to camera body front

    # MicroSD (TF_CARD) socket keepout (top-left)
    tf_x_min: float = -32.70
    tf_x_max: float = -16.60
    tf_z_min_off: float = 11.95
    tf_z_max_off: float = 29.65
    tf_front_offset: float = 6.89
    tf_back_offset: float = 9.50

    # 3x top-edge side tactile switches (PWR, RESET, BOOT)
    switch_xs: tuple[float, ...] = (25.00, 16.50, 8.00)
    switch_z_min_off: float = 23.20
    switch_z_max_off: float = 26.85
    switch_depth_from_glass: float = 8.20

    # Fit tolerances
    display_xy_clear: float = 0.50     # per side -> FDM-friendly drop-in bore 93.44 x 62.00 (R4.0 corners)
    cover_xy_clear: float = 0.20       # per side for rear retainer cover recess
    camera_rear_clear: float = 5.60    # behind 13.40 mm optional camera before cover_front_y

    # ------------------------------------------------------------------
    # Slim Front Pod envelope
    # ------------------------------------------------------------------
    pod_center_z: float = 7.50
    pod_wall_xy: float = 6.00          # solid wall around bore -> 104.44 x 73.00 mm base shell
    pod_outer_r: float = 8.00
    front_bezel_t: float = 1.60
    front_window_pad: float = 0.50     # 0.5 mm/side around active area -> 74.44 x 49.96 mm window
    front_window_r: float = 1.50
    front_chamfer: float = 0.80
    outer_front_chamfer: float = 1.00

    # Rear retainer cover sits at Y = -4.35 .. -2.55
    rear_cover_t: float = 1.80
    cover_back_y: float = -2.55

    # ------------------------------------------------------------------
    # Integrated Enclosed Right Side Cowl (+X) — Dual-Mode USB-C:
    # supports BOTH 90° rear-exit adapter AND direct straight side-exit cable
    # ------------------------------------------------------------------
    cowl_extra_w: float = 2.20         # extends pod right from X=+52.22 to X=+54.42 (106.64 mm total)
    usbc_port_inset_from_glass: float = 6.21  # port face X = +40.01 mm (from 35B.stp)
    usbc_depth_from_glass: float = 8.72       # center Y depth behind glass front (from 35B.stp)
    usbc_adapter_ext_x: float = 11.00  # user-measured total extension from port face (+40.01..+51.01)
    usbc_adapter_w: float = 12.80      # user-measured 90° USB-C adapter width (vertical Z in landscape)
    usbc_adapter_t: float = 8.00       # user-measured 90° USB-C adapter body thickness (X width)
    usbc_chamber_h: float = 13.60      # 0.40/side cradle for 12.8 mm 90° & 0.60/side for straight boot
    usbc_side_port_y_h: float = 9.20   # Y depth of side pass-through slot (centered on port_y)
    usbc_side_port_z_h: float = 13.60  # Z height of side pass-through slot (flush with chamber)
    usbc_side_port_r: float = 2.50     # rounded corners (8.6 mm support-free bridge when printed flat)
    usbc_straight_w: float = 12.40     # reference straight USB-C overmold height (vertical Z)
    usbc_straight_t: float = 7.20      # reference straight USB-C overmold thickness (Y depth)
    usbc_straight_len: float = 22.00   # reference straight USB-C overmold length (+X from port face)
    usbc_straight_r: float = 2.20      # reference straight USB-C overmold corner radius
    cover_usbc_notch_x_min: float = 42.20  # rear cover U-notch inner edge (clears adapter & +36 boss)

    # ------------------------------------------------------------------
    # Ultra-compact skeleton 12° stand (100% reversible USB-RIGHT / USB-LEFT)
    # ------------------------------------------------------------------
    stand_tilt_deg: float = 12.0             # sleek upward screen tilt (support-free)
    stand_base_w: float = 56.0               # wide enough for stable 3.5" touch input
    stand_base_y_min: float = -26.0          # tucked 3.5 mm behind pod front chin
    stand_base_y_max: float = 14.0           # 40.0 mm total depth
    stand_base_t: float = 2.60               # rigid base frame on Z = 0
    stand_base_r: float = 5.0                # soft rounded base corner radius
    stand_top_corner_r: float = 4.5          # rounded upper corners on spine & gussets
    stand_pod_rear_center_z: float = 42.00   # world Z of rear-cover center at (0, 0, 42.00)

    stand_wall_w: float = 54.0               # encloses ±20.0 M2 CSK w/ 7 mm outer margin
    stand_wall_t: float = 3.20               # spine thickness
    stand_fin_t: float = 2.80                # slim rear gussets |X|=24.2..27.0 (48.4 mm channel)
    stand_mount_z_half: float = 6.00         # trimmed spine top (~47.9 mm world Z)
    stand_gap_y: float = 0.05                # nominal mating gap between cover rear & stand

    stand_screw_x: float = 20.00             # 2x M2x6 flat-head screws at (±20.0, cz)
    stand_screw_clear_d: float = 2.40        # thru-hole diameter in stand spine
    stand_screw_csk_d: float = 4.00          # rear 45° countersink diameter

    stand_pin_x: float = 10.00               # 2x alignment pins at (±10.0, cz)
    stand_pin_d: float = 3.40                # pin diameter on stand (1.00 mm proud)
    stand_pin_len: float = 1.00              # proud engagement length into cover socket
    stand_pin_hole_d: float = 3.80           # blind socket diameter in cover (0.20 mm/side)
    stand_pin_hole_depth: float = 1.30       # blind socket depth (0.30 mm tip clearance)

    cover_mount_bar_w: float = 50.0          # internal solid boss bar on rear cover
    cover_mount_bar_h: float = 8.4           # centered on Z = cz (cz ± 4.2)
    cover_mount_bar_depth: float = 5.0       # extends Y = -9.35..-4.35 (clears camera by 0.60 mm!)
    cover_mount_pilot_depth: float = 5.80    # blind M2 pilot from cover_back_y (1.00 mm solid cap)

    # ------------------------------------------------------------------
    # Rear cover fasteners (4x M2x6 flat-head self-tapping in pod lands)
    # ------------------------------------------------------------------
    m2_pilot_d: float = 1.65
    m2_clear_d: float = 2.30
    m2_csk_d: float = 3.80

    # ------------------------------------------------------------------
    # Derived properties
    # ------------------------------------------------------------------
    @property
    def active_cx(self) -> float:
        return 0.5 * ((-self.glass_w * 0.5 + self.left_bezel_w) + (self.glass_w * 0.5 - self.right_bezel_w))

    @property
    def bore_w(self) -> float:
        return self.glass_w + 2.0 * self.display_xy_clear

    @property
    def bore_h(self) -> float:
        return self.glass_h + 2.0 * self.display_xy_clear

    @property
    def bore_r(self) -> float:
        return 4.00  # tighter than R6.00 nominal glass so corners never bind after FDM rounding

    @property
    def window_w(self) -> float:
        return self.active_w + 2.0 * self.front_window_pad

    @property
    def window_h(self) -> float:
        return self.active_h + 2.0 * self.front_window_pad

    @property
    def pod_w(self) -> float:
        return self.glass_w + 2.0 * self.pod_wall_xy

    @property
    def pod_h(self) -> float:
        return self.glass_h + 2.0 * self.pod_wall_xy

    @property
    def pod_x_min(self) -> float:
        return -self.pod_w * 0.5

    @property
    def pod_x_max(self) -> float:
        return self.pod_w * 0.5

    @property
    def cowl_x_max(self) -> float:
        return self.pod_x_max + self.cowl_extra_w

    @property
    def cover_front_y(self) -> float:
        return self.cover_back_y - self.rear_cover_t  # -4.35 mm

    @property
    def pod_front_y(self) -> float:
        # Leaves 5.60 mm behind 13.40 mm optional camera before cover_front_y -> -25.00 mm (22.45 mm deep)
        return self.cover_front_y - self.camera_rear_clear - self.camera_t - 0.05 - self.front_bezel_t

    @property
    def pod_back_y(self) -> float:
        return self.cover_back_y  # -2.55 mm (flush with cover rear face)

    @property
    def cover_recess_w(self) -> float:
        return self.pod_w - 2.40

    @property
    def cover_recess_h(self) -> float:
        return self.pod_h - 2.40

    @property
    def cover_w(self) -> float:
        return self.cover_recess_w - 2.0 * self.cover_xy_clear

    @property
    def cover_h(self) -> float:
        return self.cover_recess_h - 2.0 * self.cover_xy_clear

    @property
    def cover_r(self) -> float:
        return max(1.0, self.pod_outer_r - 1.20 - self.cover_xy_clear)

    @property
    def m2_boss_xy(self) -> list[tuple[float, float]]:
        # Pinned at (±36.00, cz ± 32.90) so rear_retainer_cover & top_stand stay 100% unchanged!
        # Leaves 1.075 mm solid wall between Ø1.65 pilot hole and 31.00 mm bore edge.
        bx = 36.00
        bz_off = 32.90
        return [
            (-bx, self.pod_center_z - bz_off),
            ( bx, self.pod_center_z - bz_off),
            (-bx, self.pod_center_z + bz_off),
            ( bx, self.pod_center_z + bz_off),
        ]
