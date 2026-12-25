# Waveshare 2.0" Landscape Top-of-Machine Bolted Stand — Lelit Elizabeth (PL92T)

Parametric, **100% support-free** 3D-printable landscape enclosure and **slim `12°`-tilted stand** for the **Waveshare ESP32-S3-Touch-LCD-2 (SKU: 29667, `58.8 × 37.1 mm`)** designed to sit cleanly at the front of the Lelit Elizabeth cup-warmer tray without taking up cup space:
- **Rock-solid bolted mounting (no loose edge hooks):** The rear cover bolts directly onto `top_stand.stl` with **2× `M2 × 6 mm` flat-head screws** plus **2× alignment pins** along the horizontal centerline `Z = cz`.
- **100% reversible (USB-C on LEFT or RIGHT):** Because both screws and alignment pins sit on `Z = cz`, simply unscrew the 2 stand bolts, flip the entire enclosed pod 180°, bolt back onto the same stand, and press **Rotate** under **Menu → System → Rotation** (`USB Left` ↔ `USB Right`).
- **Reuses `slim_front_pod.stl` and `rear_retainer_cover.stl` verbatim:** Only `top_stand.stl` changed for this slim update.
- **Slim enclosed USB-C cowl:** Tailored to your **`11.0 mm` extension × `12.8 mm` wide × `8.0 mm` thick** 90° USB-C adapter (`2.63 mm` port inset per `size.png`, `0.63 mm` outer clearance inside the cowl, and a clean **`-X` pass-through U-notch** in `rear_retainer_cover`).
- **Ultra-compact lightweight skeleton stand:** `40.0 × 28.0 × 32.1 mm` hollowed base frame with a `45°` pointed-arch spine (**`~6 g` PETG — >50% less filament**, only **`+7.0 mm`** behind center to maximize cup-warmer tray space), slim rear gussets (`32.8 mm` open screwdriver channel), `12°` upward screen tilt, and generous clearance above the machine top surface for the rear USB-C cable.

---

## Output Files (`output/`)

| File | Qty | Description | Print Orientation |
| --- | --- | --- | --- |
| [`slim_front_pod.stl`](output/slim_front_pod.stl) / [`.step`](output/slim_front_pod.step) | 1× | Landscape bezel (`75.8 × 48.3 × 21.95 mm` incl. slim left cowl) with straight-through `59.1 × 37.4 mm` drop-in bore, `42.2 × 32.0 mm` chamfered window, enclosed left USB-C cowl (`11.0 mm` ext, `13.5 mm` cradle), right vent slots, and 4× M2 pilot bosses *(unchanged — reuse if already printed)* | Front-face-down (`Z = 0`) |
| [`rear_retainer_cover.stl`](output/rear_retainer_cover.stl) / [`.step`](output/rear_retainer_cover.step) | 1× | Flush 180°-reversible rear plate (`67.2 × 45.5 mm`) with left-edge USB-C pass-through U-notch, internal mounting bar (2× blind `Ø1.65` M2 pilots + 2× `Ø3.8` pin sockets on `Z = cz`), 4× symmetric standoff pads, 4× unobstructed vent slots, symmetric `BOOT`/`RST` pinholes, and 4× M2 45° CSK holes *(unchanged)* | Outer-face-down (`Z = 0`, bar UP) |
| [`top_stand.stl`](output/top_stand.stl) / [`.step`](output/top_stand.step) | 1× | Ultra-compact `12°`-tilted skeleton stand (`40.0 × 28.0 × 32.1 mm`, `~6 g` PETG, hollowed base + `45°` arched spine), slim gussets with `32.8 mm` open screwdriver channel, 2× chamfered `Ø3.4 mm` alignment pins, and 2× rear M2 45° CSK holes | Flat base down (`Z = 0`) |
| [`full_assembly.step`](output/full_assembly.step) | ref | Complete CAD assembly including display (with yellow headers), `11.0 mm` 90° USB-C adapter, `top_stand`, and Lelit top surface mockup | Reference only |

## Fastener BOM
- **6× `M2 × 6 mm` flat-head self-tapping screws** total:
  - **4×** for the `rear_retainer_cover` corners into `slim_front_pod`
  - **2×** for bolting `top_stand` into the rear cover's centerline mounting bar

## Recommended Print Settings
- **Material:** **PETG** or **ASA** (matte black matches the Lelit Elizabeth and handles gentle cup-warmer warmth).
- **Supports:** **OFF (None)** — all 3 pieces print flat on `Z = 0` (`12°` spine, `45°` arch & `~3°` slim rear gussets print cleanly support-free).
- **Layer height:** `0.20 mm` (`0.16 mm` optional for extra-clean bezel chamfer).
- **Walls:** `4` perimeters.
- **Infill:** `25%` Gyroid.

## Assembly
1. Drop the Waveshare 2.0" display (`58.8 × 37.1 mm`) **straight in from the rear, face-down, USB-C port facing the cowl side** into the snug `59.1 × 37.4 mm` bore.
2. Plug your `11.0 mm` ext × `12.8 mm` wide × `8.0 mm` thick **90° USB-C adapter** straight into the port from behind, seated snugly inside the `13.5 mm` anti-rotation cradle, with the cable exiting rearward.
3. Seat `rear_retainer_cover` flush into the pod recess (its left-edge U-notch clears the adapter body cleanly) and fasten with **4× `M2 × 6`** flat-head screws.
4. Engage the pod onto `top_stand`'s **2× alignment pins** (USB-C on either **LEFT** or **RIGHT**), and secure with **2× `M2 × 6`** flat-head screws from the rear open channel.
5. *(Optional)* Add thin anti-slip silicone bumper dots or removable nano-gel tape under the flat `40 × 28 mm` base feet if you want extra tap-resistance on smooth stainless/rubber machine tops.

## Swapping Cable Side (LEFT ↔ RIGHT)
1. Unscrew the **2× `M2 × 6` stand screws** on the back of `top_stand`.
2. Flip the entire enclosed pod 180° so the USB-C cowl moves to the opposite side.
3. Re-seat onto the 2 alignment pins and tighten the 2 screws.
4. On the display, open **Menu → System → Rotation** and tap **ROTATE** (`USB Left` ↔ `USB Right`, saved in NVS).

## Regenerating CAD & Renders
```bash
cd display-waveshare-2.0/hardware/mount
../../display-waveshare-1.46/hardware/mount/.venv/bin/python generate.py --qa-meshes
/Applications/Blender.app/Contents/MacOS/Blender --background --python render_qa.py
```
