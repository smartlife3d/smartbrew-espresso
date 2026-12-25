"""Parametric dimensions for the Waveshare 2.0" Landscape slim front-edge Lelit Elizabeth mount.

Verified from official Waveshare ESP32-S3-Touch-LCD-2 (SKU: 29667) mechanical drawing (size.png).
All dimensions are in millimeters (mm).

Coordinate convention across the entire assembly (LANDSCAPE, USB-C on LEFT):
  - X = 0 is centered left-to-right on the 58.80 mm display glass (-X = USB-C left, +X = antenna right)
  - Y = 0 is the front vertical matte-black face of the Lelit Elizabeth (-Y forward, +Y rearward)
  - Z = 0 is the top surface of the Lelit Elizabeth front rim (-Z downward, +Z upward)
"""

from dataclasses import dataclass


@dataclass
class MountParams:
    # ------------------------------------------------------------------
    # Waveshare ESP32-S3-Touch-LCD-2 (SKU: 29667) — Landscape, USB-C LEFT
    # ------------------------------------------------------------------
    glass_w: float = 58.80             # full outer cover-glass width (landscape)
    glass_h: float = 37.10             # full outer cover-glass height (landscape)
    glass_r: float = 2.60              # cover-glass corner radius
    glass_t: float = 1.10              # front cover-glass thickness

    active_w: float = 41.20            # active LCD opening width (landscape)
    active_h: float = 31.00            # active LCD opening height (landscape)
    left_bezel_w: float = 10.29        # USB-C (left) glass bezel margin
    right_bezel_w: float = 7.51        # antenna (right) glass bezel margin

    pcb_w: float = 48.20               # rear PCB width
    pcb_h: float = 35.00               # rear PCB height
    pcb_r: float = 3.00                # rear PCB corner radius
    pcb_left_inset: float = 3.50       # PCB left edge inset from glass left edge -> pcb_cx = -1.80

    pcb_back_t: float = 7.20           # glass front to PCB rear face
    standoff_t: float = 9.70           # glass front to 4x brass standoff rear face
    header_pin_t: float = 15.70        # glass front to yellow 14-pin header tips
    standoff_dx: float = 42.20         # horizontal spacing of 4x brass standoffs
    standoff_dz: float = 29.00         # vertical spacing of 4x brass standoffs
    header_dz: float = 30.48           # vertical spacing between top/bottom 14-pin header rows
    header_row_w: float = 35.60        # 14 pins x 2.54 mm

    # Fit tolerances
    display_xy_clear: float = 0.15     # per side -> snug drop-in bore 59.10 x 37.40
    cover_xy_clear: float = 0.20       # per side for rear retainer cover recess
    dovetail_clear: float = 0.30       # smooth lateral FDM slide fit for twin rim hooks
    dovetail_y_clear: float = 0.35     # extra front-face Y clearance so bridge droop never binds
    header_rear_clear: float = 2.80    # behind 15.70 mm header tips before cover_front_y (clears rib!)

    # ------------------------------------------------------------------
    # Slim Front Pod envelope (straddles Lelit front rim at Y = 0, Z = 0)
    # ------------------------------------------------------------------
    pod_center_z: float = 7.50         # puts USB-C (12.8 mm) completely above Z = 0 rim!
    pod_wall_xy: float = 5.60          # solid wall around bore -> 70.0 x 48.3 mm, encloses 4x M2 CSK
    pod_outer_r: float = 6.00
    front_bezel_t: float = 1.60
    front_window_pad: float = 0.50     # 0.5 mm/side around active area -> 42.2 x 32.0 mm window
    front_window_r: float = 1.50
    front_chamfer: float = 0.80
    outer_front_chamfer: float = 1.00

    # Rear retainer cover sits at Y = -4.35 .. -2.55 (leaves 2.53 mm pocket for 2.40 mm hook strap)
    rear_cover_t: float = 1.80
    cover_back_y: float = -2.55

    # ------------------------------------------------------------------
    # Integrated Enclosed Left Side Cowl (-X, hides 100% of 90° USB-C adapter)
    # ------------------------------------------------------------------
    cowl_extra_w: float = 5.80         # extends pod left from X=-35.00 to X=-40.80 (75.8 mm total)
    cowl_corner_r: float = 6.00
    usbc_port_inset_from_glass: float = 2.63  # measured from size.png (port face X = -26.77 mm)
    usbc_adapter_ext_x: float = 11.00  # user-measured total extension from port face (-26.77..-37.77)
    usbc_adapter_w: float = 12.80      # user-measured 90° USB-C adapter width (vertical Z in landscape)
    usbc_adapter_t: float = 8.00       # user-measured 90° USB-C adapter body thickness (X width here)
    usbc_chamber_h: float = 13.50      # 12.80 + 0.35/side snug anti-rotation cradle
    cover_usbc_notch_x_max: float = -27.20  # rear cover U-notch inner edge (clears adapter & BOOT/RST)

    # ------------------------------------------------------------------
    # Ultra-compact skeleton 12° stand (100% reversible USB-LEFT / USB-RIGHT)
    # >50% less filament; frees cup tray; reuses pod & rear cover verbatim!
    # ------------------------------------------------------------------
    stand_tilt_deg: float = 12.0             # sleek upward screen tilt (support-free)
    stand_base_w: float = 40.0               # ultra-compact width (X)
    stand_base_y_min: float = -21.0          # tucked 5.5 mm behind pod front chin
    stand_base_y_max: float = 7.0            # 28.0 mm total depth (+2 mm past pod rear)
    stand_base_t: float = 2.20               # slim rigid base frame on Z = 0
    stand_base_r: float = 4.5                # soft rounded base corner radius
    stand_top_corner_r: float = 4.0          # rounded upper corners on spine & gussets
    stand_pod_rear_center_z: float = 27.20   # world Z of rear-cover center at (0, 0, 27.20)

    stand_wall_w: float = 38.0               # encloses ±13.0 M2 CSK w/ 4 mm outer margin
    stand_wall_t: float = 3.00               # spine thickness (~2.2 mm flange behind CSK)
    stand_fin_t: float = 2.60                # slim rear gussets |X|=16.4..19 (32.8 mm channel)
    stand_mount_z_half: float = 5.00         # trimmed spine top (~32.1 mm world Z)
    stand_gap_y: float = 0.05                # nominal mating gap between cover rear & stand

    stand_screw_x: float = 13.00             # 2x M2x6 flat-head screws at (±13.0, cz)
    stand_screw_clear_d: float = 2.40        # thru-hole diameter in stand spine
    stand_screw_csk_d: float = 4.00          # rear 45° countersink diameter

    stand_pin_x: float = 6.50                # 2x alignment pins at (±6.5, cz)
    stand_pin_d: float = 3.40                # pin diameter on stand (1.00 mm proud)
    stand_pin_len: float = 1.00              # proud engagement length into cover socket
    stand_pin_hole_d: float = 3.80           # blind socket diameter in cover (0.20 mm/side)
    stand_pin_hole_depth: float = 1.30       # blind socket depth (0.30 mm tip clearance)

    cover_mount_bar_w: float = 34.0          # internal solid boss bar on rear cover
    cover_mount_bar_h: float = 7.6           # clears yellow headers (cz ± 13.94) by >10 mm
    cover_mount_bar_depth: float = 5.0       # extends Y = -9.35..-4.35 (clears PCB by 6.3 mm)
    cover_mount_pilot_depth: float = 5.80    # blind M2 pilot from cover_back_y (1.0 mm cap)

    # ------------------------------------------------------------------
    # Rear cover fasteners (4x M2x6 flat-head self-tapping in pod corners)
    # ------------------------------------------------------------------
    m2_pilot_d: float = 1.65
    m2_clear_d: float = 2.30
    m2_csk_d: float = 3.80
    m2_boss_inset_from_outer: float = 3.80  # center at (±30.80, cz ± 19.95): ~0.95 mm wall both sides

    # ------------------------------------------------------------------
    # Derived properties
    # ------------------------------------------------------------------
    @property
    def active_cx(self) -> float:
        return 0.5 * ((-self.glass_w * 0.5 + self.left_bezel_w) + (self.glass_w * 0.5 - self.right_bezel_w))

    @property
    def pcb_cx(self) -> float:
        return (-self.glass_w * 0.5 + self.pcb_left_inset) + self.pcb_w * 0.5

    @property
    def bore_w(self) -> float:
        return self.glass_w + 2.0 * self.display_xy_clear

    @property
    def bore_h(self) -> float:
        return self.glass_h + 2.0 * self.display_xy_clear

    @property
    def bore_r(self) -> float:
        return self.glass_r + self.display_xy_clear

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
    def cowl_x_min(self) -> float:
        return self.pod_x_min - self.cowl_extra_w

    @property
    def cover_front_y(self) -> float:
        return self.cover_back_y - self.rear_cover_t  # -4.35 mm

    @property
    def pod_front_y(self) -> float:
        # Leaves >= 1.70 mm clearance behind 15.70 mm yellow header pin tips before cover_front_y
        # so hook insertion tenon at Y = -5.37 clears pins (-6.05) cleanly by 0.68 mm!
        return self.cover_front_y - self.header_rear_clear - self.header_pin_t - 0.05 - self.front_bezel_t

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
    def rib_front_y(self) -> float:
        return self.cover_front_y - self.rib_thick  # -6.75 mm

    @property
    def dt_top_z(self) -> float:
        return self.tenon_z_top + 0.15  # +3.65 mm (2.55 mm solid roof stop to rib_z_top +6.20)

    @property
    def m2_boss_xy(self) -> list[tuple[float, float]]:
        # Along straight top/bottom horizontal lands (fully clear of R=6 corners and bore!)
        bx = 24.50
        bz_off = self.bore_h * 0.5 + 2.15  # 20.85 mm (2.15 mm from bore, 2.05 mm inside cover edge)
        return [
            (-bx, self.pod_center_z - bz_off),
            ( bx, self.pod_center_z - bz_off),
            (-bx, self.pod_center_z + bz_off),
            ( bx, self.pod_center_z + bz_off),
        ]
