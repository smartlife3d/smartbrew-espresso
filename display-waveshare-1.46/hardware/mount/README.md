# Waveshare 1.46" Enclosed Slim Front-Edge Mount — Lelit Elizabeth (PL92T)

Parametric, **100% support-free** 3D-printable mount for the **Waveshare ESP32-S3-Touch-LCD-1.46 (SKU: 29565, cover-glass variant)** positioned **flush on the front edge of the matte-black Lelit Elizabeth** with:
- **Enclosed seamless front cowl** hiding 100% of the 12-o'clock 90° USB-C adapter and cable from the front view (cable exits only straight out the rear behind the rim).
- **Twin tight-fit edge hook clips** sized to your measured **`2.2 mm` thick × `7.8 mm` max height** Lelit front edge (`2.36 → 2.24 mm` tapered PETG friction grip, `7.20 mm` jaw drop).

---

## Output Files (`output/`)

| File | Qty | Description | Print Orientation |
| --- | --- | --- | --- |
| [`slim_front_pod.stl`](output/slim_front_pod.stl) / [`.step`](output/slim_front_pod.step) | 1× | Slim circular bezel (`Ø56.8 × 16.0 mm`) with snug straight-through `Ø45.05 mm` drop-in bore, **snug `13.5 mm` anti-rotation USB-C cradle** (for `12.8 mm` 90° adapter), enclosed top cowl (`43.2 mm` wide), side speaker vents, twin hidden dovetail sockets & rear keyhole bays | Front-face-down (`Z = 0`) |
| [`rear_retainer_cover.stl`](output/rear_retainer_cover.stl) / [`.step`](output/rear_retainer_cover.step) | 1× | Flush rear plate (`Ø53.4 mm`) with `2.20 mm` right-side (back view) support bump, 4 through speaker grille slots, `BOOT`/`RST` pinholes, and 2× enclosed M2 45° CSK holes (**unchanged from v2.3**) | Outer-face-down (`Z = 0`, bump UP) |
| [`lelit_edge_hook.stl`](output/lelit_edge_hook.stl) / [`.step`](output/lelit_edge_hook.step) | **2×** | Tight-fit inverted-U clip for the `2.2 × 7.8 mm` rim, `6.4 mm` width & raised tenon (`-6.15 .. +6.05 mm`) (**unchanged from v2.3**) | Side-down (`Z = 0`) |
| [`full_assembly.step`](output/full_assembly.step) | ref | Complete CAD assembly including display, 90° USB-C adapter, and Lelit rim mockups | Reference only |

## Fastener BOM
- **2× `M2 × 6 mm` flat-head self-tapping screws** (secures `rear_retainer_cover` into `Ø1.65 mm` pilot bosses).

## Recommended Print Settings
- **Material:** **PETG** or **ASA** (matte black matches the Lelit Elizabeth; slight spring flex makes the tight rim clip snap firmly onto the `2.2 mm` edge without cracking).
- **Supports:** **OFF (None)** — all 4 pieces print flat on `Z = 0`.
- **Layer height:** `0.20 mm` (`0.16 mm` optional for extra-clean bevel chamfer).
- **Walls:** `4` perimeters (`100%` solid on the tight `lelit_edge_hook` clips).
- **Infill:** `25%` Gyroid.

## Assembly
1. **Install both hooks BEFORE the display:** Insert each `lelit_edge_hook` straight forward into the open rear keyhole entry bay below the dovetail slot (`~12.9 mm` lower), then slide it straight **UP** until the dovetail tenon stops against the top roof.
2. Drop the Waveshare 1.46" display (`Ø44.75 × 12.20 mm` left / `10.02 mm` right) **straight in from the rear, face-down (USB-C at 12 o'clock)** — the snug `Ø45.05 mm` bore runs straight through with no rear undercut and clears both seated hooks.
3. Seat `rear_retainer_cover` flush into the rear recess (its `2.20 mm` inner bump supports the thinner `10.02 mm` right-hand speaker side) and fasten with **2× `M2 × 6`** screws (locks both hooks upward).
4. Plug your **90° USB-C adapter** straight down into the 12-o'clock port from behind, routing the cable out the rear of the enclosed cowl.
5. Press the twin tight-fit clips firmly down over the Lelit Elizabeth's `2.2 × 7.8 mm` front edge until seated.

## Customizing Rim Fit
```bash
cd display-waveshare-1.46/hardware/mount
uv run generate.py --qa-meshes --rim-width 2.2 --rim-height 7.8 --hook-drop 7.2
/Applications/Blender.app/Contents/MacOS/Blender --background --python render_qa.py
```
