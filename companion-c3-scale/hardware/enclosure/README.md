# Companion ESP32-C3 Espresso Scale — Parametric 3D Enclosure

A compact, low-profile, **100% support-free** parametric enclosure generator built with **Python + `build123d`** for the Companion ESP32-C3 + HX711 BLE Espresso Scale.

- **Footprint (default `hw763` touch):** `102.0 × 106.0 × 27.5 mm` (`102.0 × 83.0 mm` weighing pan, sized for an espresso cup base; `27.5 mm` low-profile height via a **90°-rotated vertical 18650 battery module**)
- **Touch module options:**
  - `hw763` (default): Red mini TTP223 (`14.2 × 10.9 mm`) behind a solid `0.8 mm` capacitive membrane
  - `blue_24x24` (`--touch blue_24x24`): Blue TTP223 (`23.8 × 24.2 mm`, auto-expands bezel depth `+10 mm` to `102.0 × 116.0 × 27.5 mm`)
- **Zero supports:** Every overhang uses ≥45° cones/chamfers or short flat bridges; all parts export pre-oriented flat on `Z = 0`.

---

## Output Files (`output/`)

| File | Description | Print Orientation |
| ---- | ----------- | ----------------- |
| [`base_chassis.stl`](output/base_chassis.stl) / [`.step`](output/base_chassis.step) | Main lower body, chamfered vertical `CHG` + horizontal `MCU` USB-C ports, solid-wall switch pocket, load-cell fixed boss, vertical battery slot & staggered clamp posts | Bottom-down (`Z = 0`) |
| [`front_bezel.stl`](output/front_bezel.stl) / [`.step`](output/front_bezel.step) | Front panel with 0.91" OLED beveled window & capacitive touch membrane | Top-face-down (`Z = 0`) |
| [`weighing_pan.stl`](output/weighing_pan.stl) / [`.step`](output/weighing_pan.step) | Floating drip-skirt weighing platform with M5 load-cell pedestal & cup ring | Top-face-down (`Z = 0`) |
| [`retainers_and_spacers.stl`](output/retainers_and_spacers.stl) / [`.step`](output/retainers_and_spacers.step) | 5× PCB/switch retainers (incl. full-contact switch backstop), 2× vertical battery top clamps, 2× pan M5 screw caps | Flat as exported (`Z = 0`) |
| [`full_assembly.step`](output/full_assembly.step) | Full enclosure + 3D hardware mockups for CAD / slicer inspection | Reference only |
| `output/renders/*.png` | 6 headless Blender QA renders (assembled, exploded, interior, underside, section) | Reference only |

---

## Hardware & Screw BOM

### Electronics Modules

- **MCU:** ESP32-C3 SuperMini (`22.52 × 18.0 mm`, optional USB-C exposed on left wall)
- **Load Cell:** 1 kg YZC-131 beam (`80.0 × 12.7 × 12.7 mm`, **M5** top/load end, **M4 or M5** bottom/fixed end)
- **ADC:** XFW-HX711 (`24.5 × 16.0 mm`)
- **Display:** 0.91" 128×32 SSD1306 I2C OLED (`38.0 × 12.0 mm`)
- **Touch:** Red mini TTP223 `HW-763` (`14.2 × 10.9 mm`, default) **or** Blue `23.8 × 24.2 mm` TTP223
- **Battery & Charger:** AETHER `LI-M-1P-D` 18650 UPS/charger board (`89.0 × 22.0 mm`, mounted vertically with `-Y` component/USB-C side facing forward and 18650 cell facing rearward) + 18650 cell
- **Power Switch:** `SUNGMUN-21` right-angle slide switch (retained behind a `1.0 mm` front wall + full-contact backstop clamp)

### Fasteners

| Screw | Qty | Where Used | Notes |
| ----- | --- | ---------- | ----- |
| **M1.7 × 6** | **10×** | 2× OLED retainer, 2× Touch retainer, 2× C3 retainer, 2× HX711 retainer, 2× Switch backstop retainer | Self-tapping into `Ø1.45 mm` pilot bosses |
| **M3 × 12** | **4×** | 2× Vertical 18650 battery top clamps (1 rear-left post + 1 front-right post) + 2× Front bezel from base underside | Self-tapping into `Ø2.75 mm` pilot bosses |
| **M4 or M5 × 10–12** *(for YZC-131)* | **2×** | Load cell fixed end (`+X` side) from base underside | `Ø5.3 mm / Ø9.2 mm` counterbore fits M4 or M5; add `1–2 mm` stick-on silicone feet on base corners |
| **M5 × 10–14** *(for YZC-131)* | **2×** | Load cell load end (`-X` side) from weighing pan top counterbores | `Ø5.4 mm / Ø10.6 mm` counterbore + 45° cone fits flat-head countersunk or socket M5; covered by `2×` printed `pan_screw_cap` plugs |

---

## Recommended 3D Print Settings (Bambu Studio / FDM)

- **Supports:** **OFF (None)** — all overhangs and counterbores are 45° support-free.
- **Layer height:** `0.20 mm` (use `0.16 mm` if you want extra-fine 45° bevels on the OLED window).
- **Walls / Perimeters:** `4` walls (`~1.6 mm` wall strength for rigid load-cell mounting bosses and the `1.0 mm` switch retaining wall).
- **Infill:** `20–25%` Gyroid (use `40%+` or modifier mesh on the weighing pan pedestal & base load-cell boss for zero flex).
- **Material:** **PETG** recommended (resists heat near espresso machines and won't creep under constant load-cell bolt tension); PLA+ also works for bench testing.
- **Orientation:** All 4 STL files are already placed flat on `Z = 0` in their optimal print orientation — import directly without rotating.

---

## Step-by-Step Assembly

1. **Test-fit retainers & clamps:** Check that `M3×12` screws pass through the 2 battery top clamps and `M1.7×6` screws clear the holes in the 5 PCB/switch retainers.
2. **Install the 1 kg Load Cell (base):** Insert 2× `M4` or `M5×10–12` screws from the bottom of `base_chassis` into the `+X` fixed end of the YZC-131 bar (`+` wire-exit end). Confirm the moving half (`-X`) floats `3.4 mm` above the floor and touches nothing else.
3. **Install the Vertical 18650 Battery Module:** Slide the `AETHER LI-M-1P-D` PCB vertically into the rear floor locating slot with the `-Y` component/capacitor side facing forward, the 18650 holder facing rearward (`+Y`), and the vertical `USB-C` aligned with the left-wall `CHG` cutout. Place the 2 printed **battery top clamps** over the top corners of the PCB (rear-left post pointing forward, front-right post rotated 180° pointing rearward) and secure with 2× `M3×12` screws.
4. **Install Power Switch, HX711 & ESP32-C3:**
   - Slide the `SUNGMUN-21` switch into the right-wall pocket (`+X`) so its red knob projects through the slot while the blue body presses solidly against the `1.0 mm` front wall (pins pointing downward). Drop the **switch backstop retainer** over the top and behind the switch body and fasten with 2× `M1.7×6` screws.
   - Solder/connect wiring (see [`companion-c3-scale/README.md`](../../README.md)). Seat the `HX711` and `ESP32-C3 SuperMini` (`USB-C` facing `-X` `MCU` cutout) on their rails and secure with their retainers (`2× M1.7×6` each).
5. **Populate the Front Bezel:**
   - Seat the `0.91" OLED` glass-down into its beveled window pocket and clamp with the offset OLED retainer (`2× M1.7×6`).
   - Seat the `HW-763` touch board copper-pad-down directly against the `0.8 mm` sensing membrane (under the debossed ring) and clamp with the dual-foot touch retainer (`2× M1.7×6`).
6. **Close Front Bezel:** Tuck wiring neatly into the open front cavity, seat `front_bezel` onto `base_chassis`, and fasten from underneath with 2× `M3×12` screws.
7. **Mount Weighing Pan:** Lower `weighing_pan` over the splash dam (`1.5 mm` gap from bezel, `1.7 mm` clear above the vertical battery PCB and `3.55 mm` above the 18650 cell). Thread 2× `M5×10–14` flat-head or socket screws through the pan top counterbores into the load cell's `-X` holes, then press in the 2 printed flush `pan_screw_cap` plugs. Stick silicone feet on the 4 bottom corners of the base.

---

## Regenerating & Customizing Parameters

All geometry is driven by [`params.py`](params.py):

```bash
cd companion-c3-scale/hardware/enclosure

# Default (HW-763 mini touch, C3 + Battery USB-C both exposed)
uv run generate.py

# Blue 24x24 touch module variant (expands enclosure depth to 116 mm)
uv run generate.py --touch blue_24x24

# Hide ESP32-C3 USB-C cutout (only expose battery charging USB-C)
uv run generate.py --no-c3-usbc

# Run B-Rep interference checks only (no file output)
uv run generate.py --check-only

# Regenerate + render all 6 QA PNGs in headless Blender
uv run generate.py --qa-meshes && /Applications/Blender.app/Contents/MacOS/Blender --background --python render_qa.py
```

Edit any dimension in [`params.py`](params.py) (`ScaleParams` dataclass — PCB tolerances, wall thickness, USB-C cutout size, screw pilot diameters, etc.) and re-run `uv run generate.py` to regenerate all STL/STEP files and verify `0.0000 mm³` collisions automatically.
