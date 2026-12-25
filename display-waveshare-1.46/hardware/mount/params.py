"""Parametric dimensions for the Waveshare 1.46" slim front-edge Lelit Elizabeth mount.

All dimensions are in millimeters (mm).
Coordinate convention across the entire assembly:
  - X = 0 is centered left-to-right on the display & 12-o'clock USB-C adapter
  - Y = 0 is the front vertical matte-black face of the Lelit Elizabeth (-Y forward, +Y rearward)
  - Z = 0 is the top surface of the Lelit Elizabeth front rim (-Z downward, +Z upward)
"""

from dataclasses import dataclass


@dataclass
class MountParams:
    # ------------------------------------------------------------------
    # Waveshare ESP32-S3-Touch-LCD-1.46 (SKU: 29565, Cover Glass)
    # Mounted inverted 180° so the USB-C receptacle sits at 12 o'clock (top)
    # ------------------------------------------------------------------
    glass_dia: float = 44.75           # user-measured full outer screen diameter
    glass_t: float = 2.00
    active_dia: float = 36.96
    pcb_dia: float = 42.58
    board_stack_t: float = 12.20       # left (+X from back? no, pin-header side) max thickness
    right_side_t: float = 10.02        # thinner right-hand side from back view (-X)

    # Fit tolerances
    display_xy_clear: float = 0.15     # per side -> snug straight-through Ø 45.05 bore
    rear_clear: float = 0.35           # behind 12.20 mm stack before rear cover
    cover_xy_clear: float = 0.20       # per side for rear retainer cover recess
    dovetail_clear: float = 0.18       # per side slide fit for twin rim hooks

    # ------------------------------------------------------------------
    # Slim Front Pod envelope (flush against Lelit front face at Y = 0)
    # ------------------------------------------------------------------
    pod_od: float = 56.8
    front_bezel_t: float = 1.6
    front_window_dia: float = 40.2     # leaves full Ø 36.96 active touch area open
    front_chamfer: float = 0.8         # 45° comfort chamfer on screen opening
    outer_front_chamfer: float = 1.0   # sleek beveled front rim
    rear_cover_t: float = 1.8
    display_top_below_rim: float = 2.40  # raises 12 mm USB-C adapter above rim & hook arch

    # ------------------------------------------------------------------
    # Integrated Enclosed Top Cowl (hides 100% of USB-C adapter & hooks from front)
    # ------------------------------------------------------------------
    cowl_width: float = 43.2           # X = -21.6 .. +21.6 (blends cleanly with Ø56.8 pod)
    cowl_top_z: float = 12.8           # inner ceiling +11.0 (1.4 mm above 12 mm adapter top)
    cowl_roof_t: float = 1.8           # solid roof above USB-C chamber
    cowl_corner_r: float = 6.0         # rounded upper-left & upper-right front corners
    usbc_adapter_w: float = 12.8       # user-measured 90° USB-C adapter width
    usbc_chamber_w: float = 13.5       # 12.8 + 0.35/side snug anti-rotation fit (X = -6.75 .. +6.75)

    # ------------------------------------------------------------------
    # Lelit Elizabeth matte-black front rim geometry (USER MEASURED)
    # ------------------------------------------------------------------
    rim_width: float = 2.20            # measured edge thickness (Y = 0 .. 2.20)
    rim_height: float = 7.80           # measured max vertical height (Z = -7.80 .. 0)
    rim_top_clear: float = 0.25        # small clearance above rim top inside hook arch
    hook_slot_top_w: float = 2.36      # +0.16 mm snug upper clearance
    hook_slot_bot_w: float = 2.24      # subtle elastic pinch near bottom tip (tight PETG fit)
    hook_inner_drop: float = 7.20      # 0.60 mm clear of 7.80 max height so it seats fully
    hook_wall_t: float = 2.40          # strong slim spring-clip strap thickness

    # ------------------------------------------------------------------
    # Twin rear dovetail hook sockets (hidden inside cowl flanking USB-C chamber)
    # ------------------------------------------------------------------
    cheek_x_inner: float = 14.2        # clears display width X=13.85 at z_jaw_bot=-7.20
    cheek_x_outer: float = 20.6        # 6.4 mm wide hooks, hidden behind 43.2 mm cowl
    cheek_top_z: float = 8.00          # dt_top_z = 6.20, below cowl R=6.0 corner arc
    cheek_bottom_z: float = -6.60      # clears Ø45.05 bore top (-7.29) at X=14.2 by 0.69 mm

    dt_depth_y: float = 3.0            # dovetail slot depth forward into cowl
    dt_neck_w: float = 3.4             # narrow opening width at cheek rear face
    dt_base_w: float = 5.0             # flared interior width
    dt_top_roof_t: float = 1.80        # solid roof stop resisting downward gravity
    hook_insert_dz: float = -12.9      # tenon top -6.85 clears cheek_bottom_z -6.60

    # ------------------------------------------------------------------
    # Rear cover fasteners (2x M2x6 flat-head self-tapping) + right-side bump
    # ------------------------------------------------------------------
    m2_pilot_d: float = 1.65
    m2_clear_d: float = 2.30
    m2_csk_d: float = 3.80
    m2_boss_r: float = 24.6            # inside solid 5.875 mm wall (Ø45.05 bore .. Ø56.8 OD)
    m2_boss_od: float = 4.0
    m2_boss_angles_deg: tuple[float, float] = (225.0, 315.0)

    # Right-side (back view = -X) support bump for thinner 10.02 mm speaker side
    right_bump_h: float = 2.20         # leaves 10.35 mm depth (0.33 mm clear of 10.02 mm back)
    right_bump_cx: float = -12.8
    right_bump_cz_rel: float = -2.0
    right_bump_w: float = 10.5
    right_bump_h_z: float = 11.5
    right_bump_r: float = 2.5
    right_bump_clip_r: float = 19.5

    # ------------------------------------------------------------------
    # Derived properties
    # ------------------------------------------------------------------
    @property
    def display_bore_dia(self) -> float:
        return self.glass_dia + 2.0 * self.display_xy_clear

    @property
    def cavity_depth(self) -> float:
        return self.board_stack_t + self.rear_clear

    @property
    def pod_depth(self) -> float:
        return self.front_bezel_t + self.cavity_depth + self.rear_cover_t

    @property
    def pod_front_y(self) -> float:
        return -self.pod_depth

    @property
    def pod_center_z(self) -> float:
        return -(self.display_top_below_rim + self.glass_dia * 0.5)

    @property
    def cover_front_y(self) -> float:
        return -self.rear_cover_t

    @property
    def cover_recess_dia(self) -> float:
        return self.pod_od - 3.0  # Ø 54.2 recess (R=27.1) encloses M2 holes cleanly

    @property
    def cover_dia(self) -> float:
        return self.cover_recess_dia - 2.0 * self.cover_xy_clear

    @property
    def cheek_center_x(self) -> float:
        return 0.5 * (self.cheek_x_inner + self.cheek_x_outer)

    @property
    def cheek_width(self) -> float:
        return self.cheek_x_outer - self.cheek_x_inner

    @property
    def cheek_rear_y(self) -> float:
        return -(self.hook_wall_t + 0.15)  # -2.55 mm (leaves 2.47 mm pocket for 2.40 mm strap)

    @property
    def dt_top_z(self) -> float:
        return self.cheek_top_z - self.dt_top_roof_t
