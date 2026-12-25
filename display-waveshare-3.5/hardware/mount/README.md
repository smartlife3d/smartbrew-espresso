# Waveshare 3.5B Landscape Top-of-Machine Bolted Stand — Lelit Elizabeth (PL92T)

Parametric, **100% support-free** 3D-printable landscape enclosure and **slim `12°`-tilted skeleton stand** for the **Waveshare ESP32-S3-Touch-LCD-3.5B (bare board, `92.44 × 61.00 mm`)**, modeled directly after [`display-waveshare-2.0/hardware/mount/`](../../../display-waveshare-2.0/hardware/mount/README.md):
- **Rock-solid bolted mounting (no loose hooks):** The rear cover bolts directly onto `top_stand.stl` with **2× `M2 × 6 mm` flat-head screws** plus **2× alignment pins** along the horizontal centerline `Z = cz`.
- **100% reversible (USB-C on RIGHT default or LEFT):** Because both screws and alignment pins sit on `Z = cz`, unscrew the 2 stand bolts, flip the entire enclosed pod 180°, and bolt back onto the exact same stand. *(Default USB-RIGHT matches `display-waveshare-3.5` firmware.)*
- **Dual-mode USB-C opening (90° adapter OR straight cable):** Supports **both** the `11.0 × 12.8 × 8.0 mm` 90° rear-exit USB-C adapter (`6.21 mm` port inset per Waveshare STEP, `1.01 mm` inner wall clearance, `+X` U-notch in `rear_retainer_cover`) **and** a direct straight side-exit USB-C cable (up to `~13.2 × 8.6 mm` connector boot) via the rounded `9.2 × 13.6 mm` pass-through port in the right cowl wall — pluggable/unpluggable from outside without opening the case.
- **Optional OV5640 camera & peripheral clearance:** Internal mounting bar clears the bare PCB, 4× brass standoffs, bottom `2×16` female header, **and** the optional rear OV5640 camera module.
- **Top-edge button access:** Includes 3× subtle recessed pinholes aligned with `PWR`, `RESET`, and `BOOT`.
- **Compact lightweight skeleton stand:** `56.0 × 40.0 × 47.9 mm` hollowed base frame with a `45°` pointed-arch spine, slim rear gussets (**`48.4 mm` open screwdriver channel**), `12°` upward tilt, and generous rear USB-C cable clearance above the machine top surface.

---

## Output Files (`output/`)

| File | Qty | Description | Print Orientation |
| --- | --- | --- | --- |
| [`slim_front_pod.stl`](output/slim_front_pod.stl) / [`.step`](output/slim_front_pod.step) | 1× | Landscape bezel (`106.64 × 73.00 × 22.45 mm` incl. right cowl) with straight-through `93.44 × 62.00 mm` (`0.50 mm/side` FDM clearance, `R4.0` corners) drop-in bore, `74.44 × 49.96 mm` chamfered window, dual-mode right USB-C chamber (`13.6 mm` H) with rounded `9.2 × 13.6 mm` side pass-through port for straight cables, 5× left vents, 3× top `PWR`/`RST`/`BOOT` pinholes, and 4× M2 pilot bosses | Front-face-down (`Z = 0`, open bore UP) |
| [`rear_retainer_cover.stl`](output/rear_retainer_cover.stl) / [`.step`](output/rear_retainer_cover.step) | 1× | Flush 180°-reversible rear plate (`101.64 × 70.20 × 1.80 mm`) with right-edge USB-C pass-through U-notch (`13.6 mm` H), internal mounting bar (2× blind `Ø1.65` M2 pilots + 2× `Ø3.8` pin sockets on `Z = cz`), 4× standoff support pads, 6× unobstructed vent slots, and 4× M2 45° CSK holes *(unchanged — reuse if already printed)* | Outer-face-down (`Z = 0`, bar & pads UP) |
| [`top_stand.stl`](output/top_stand.stl) / [`.step`](output/top_stand.step) | 1× | Compact `12°`-tilted skeleton stand (`56.0 × 40.0 × 47.86 mm`, hollowed base + `45°` arched spine), slim gussets with `48.4 mm` open screwdriver channel, 2× chamfered `Ø3.4 mm` alignment pins, and 2× rear M2 45° CSK holes *(unchanged — reuse if already printed)* | Flat base down (`Z = 0`) |
| [`full_assembly.step`](output/full_assembly.step) | ref | Complete CAD assembly including 3.5B board mockup (with standoffs, `2×16` header, camera & TF keepouts), `11.0 mm` 90° USB-C adapter, `top_stand`, and Lelit top surface mockup | Reference only |

## Fastener BOM
- **6× `M2 × 6 mm` flat-head self-tapping screws** total:
  - **4×** for the `rear_retainer_cover` top/bottom lands into `slim_front_pod`
  - **2×** for bolting `top_stand` into the rear cover's centerline mounting bar

## Recommended Print Settings
- **Material:** **PETG** or **ASA** (matte black matches the Lelit Elizabeth and handles gentle cup-warmer warmth).
- **Supports:** **OFF (None)** — all 3 pieces print flat on `Z = 0` (`12°` spine, `45°` arch & rear gussets are completely support-free).
- **Layer height:** `0.20 mm` (`0.16 mm` optional for extra-clean bezel chamfer).
- **Walls:** `4` perimeters.
- **Infill:** `25%` Gyroid.

## Assembly
1. Drop the bare Waveshare 3.5B display (`92.44 × 61.00 mm`) **straight in from the rear, face-down, USB-C port facing the right cowl side** (`PWR`/`RST`/`BOOT` aligned with the 3 top pinholes) into the `93.44 × 62.00 mm` (`0.50 mm/side` FDM clearance, `R4.0` corners) bore.
2. **Connect USB-C (either option):**
   - **90° rear-exit adapter:** Plug your `11.0 mm` ext × `12.8 mm` wide × `8.0 mm` thick 90° USB-C adapter straight into the port from behind, seated inside the `13.6 mm` cradle with the cable exiting rearward through the cover U-notch.
   - **Direct straight cable:** Close the rear cover first, then plug a straight USB-C cable (connector boot up to `~13.2 × 8.6 mm`) directly through the right-side `9.2 × 13.6 mm` rounded pass-through port.
3. Seat `rear_retainer_cover` flush into the pod recess (its right-edge U-notch clears the adapter body cleanly) and fasten with **4× `M2 × 6`** flat-head screws.
4. Engage the pod onto `top_stand`'s **2× alignment pins** (USB-C on **RIGHT** default or **LEFT** flipped), and secure with **2× `M2 × 6`** flat-head screws through the `48.4 mm` rear open channel.
5. *(Optional)* Add thin anti-slip silicone bumper dots or removable nano-gel tape under the flat `56 × 40 mm` base feet for extra tap-resistance on smooth stainless/rubber machine tops.

## Swapping Cable Side (RIGHT ↔ LEFT)
1. Unscrew the **2× `M2 × 6` stand screws** on the back of `top_stand`.
2. Flip the entire enclosed pod 180° so the USB-C cowl moves to the opposite side.
3. Re-seat onto the 2 alignment pins and tighten the 2 screws. *(Update display rotation in firmware if mounting upside-down.)*

## Regenerating CAD & Renders
```bash
cd display-waveshare-3.5/hardware/mount
../../../display-waveshare-1.46/hardware/mount/.venv/bin/python generate.py --qa-meshes
/Applications/Blender.app/Contents/MacOS/Blender --background --python render_qa.py
```
