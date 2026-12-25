"""CLI generator, automated B-Rep collision checker, and STL/STEP exporter."""

from __future__ import annotations

import argparse
from pathlib import Path
import trimesh
from build123d import Align, Box, Compound, Location, Part, export_step, export_stl

from enclosure import (
    build_base_chassis,
    build_front_bezel,
    build_front_bezel_asm,
    build_retainers_and_spacers,
    build_switch_retainer_asm,
    build_weighing_pan,
    build_weighing_pan_asm,
)
from hardware_mockups import build_all_mockups
from params import ScaleParams


def _intersection_volume(a: Part | Compound, b: Part | Compound) -> float:
    """Compute exact B-Rep boolean intersection volume in mm^3."""
    inter = a & b
    if inter is None:
        return 0.0
    solids = inter.solids() if hasattr(inter, "solids") else []
    if not solids:
        return 0.0
    return float(sum(s.volume for s in solids))


def run_verification(
    p: ScaleParams,
    base: Part,
    bezel_asm: Part,
    pan_asm: Part,
    sw_ret_asm: Part,
    mockups: dict[str, Compound],
) -> bool:
    """Verify 0.0 mm^3 collisions and required mechanical clearances."""
    ok = True
    print("\n=== Automated B-Rep Interference & Clearance Verification ===")
    print(f"Configuration: touch_option={p.touch_option}, size={p.width}x{p.depth}x{p.height} mm")

    enclosure_parts = {
        "BaseChassis": base,
        "FrontBezel": bezel_asm,
        "WeighingPan": pan_asm,
    }

    # 1. Part-to-part enclosure intersections
    pairs = [
        ("BaseChassis", "FrontBezel"),
        ("BaseChassis", "WeighingPan"),
        ("FrontBezel", "WeighingPan"),
    ]
    for n1, n2 in pairs:
        vol = _intersection_volume(enclosure_parts[n1], enclosure_parts[n2])
        status = "PASS" if vol < 0.01 else "FAIL"
        if vol >= 0.01:
            ok = False
        print(f"  [{status}] {n1} <-> {n2}: intersection = {vol:.4f} mm^3")

    # 2. Hardware-to-enclosure intersections
    for hw_name, hw_shape in mockups.items():
        for enc_name, enc_shape in enclosure_parts.items():
            vol = _intersection_volume(hw_shape, enc_shape)
            status = "PASS" if vol < 0.01 else "FAIL"
            if vol >= 0.01:
                ok = False
            print(f"  [{status}] {hw_name} <-> {enc_name}: intersection = {vol:.4f} mm^3")

    # 3. Hardware-to-hardware intersections
    hw_names = list(mockups.keys())
    for i in range(len(hw_names)):
        for j in range(i + 1, len(hw_names)):
            n1, n2 = hw_names[i], hw_names[j]
            vol = _intersection_volume(mockups[n1], mockups[n2])
            if vol >= 0.01:
                ok = False
                print(f"  [FAIL] {n1} <-> {n2}: intersection = {vol:.4f} mm^3")

    # 4. Critical mechanical clearances
    bat_bb = mockups["Battery_18650_Module"].bounding_box()
    pan_plate_bot_z = p.pan_top_z - p.pan_thickness
    bat_pan_gap = pan_plate_bot_z - bat_bb.max.Z
    bat_ok = bat_pan_gap >= 1.5
    if not bat_ok:
        ok = False
    print(f"  [{'PASS' if bat_ok else 'FAIL'}] Battery top (PCB/cell) -> Pan underside clearance: {bat_pan_gap:.2f} mm (req >= 1.50 mm)")
    cell_top_z = p.bat_pcb_z_min + p.bat_pcb_w * 0.5 + 9.15
    cell_pan_gap = pan_plate_bot_z - cell_top_z
    cell_ok = cell_pan_gap >= 2.0
    if not cell_ok:
        ok = False
    print(f"  [{'PASS' if cell_ok else 'FAIL'}] 18650 cell top -> Pan underside clearance: {cell_pan_gap:.2f} mm (req >= 2.00 mm)")

    lc_bb = mockups["LoadCell_1kg_YZC131"].bounding_box()
    lc_floor_gap = p.lc_mount_z - p.floor_thickness
    lc_ok = lc_floor_gap >= 3.0
    if not lc_ok:
        ok = False
    print(f"  [{'PASS' if lc_ok else 'FAIL'}] Load cell moving beam -> Floor clearance: {lc_floor_gap:.2f} mm (req >= 3.00 mm)")

    pan_skirt_gap = p.pan_skirt_bottom_z - p.chassis_weighing_wall_z
    skirt_ok = pan_skirt_gap >= 1.0
    if not skirt_ok:
        ok = False
    print(f"  [{'PASS' if skirt_ok else 'FAIL'}] Pan drip-skirt -> Chassis wall vertical gap: {pan_skirt_gap:.2f} mm (req >= 1.00 mm)")

    # 5. Switch retainer assembly clearance + 1.0 mm front retaining wall verification
    sw_ret_base_vol = _intersection_volume(sw_ret_asm, base)
    sw_ret_hw_vol = _intersection_volume(sw_ret_asm, mockups["PowerSwitch_SUNGMUN21"])
    sw_ret_ok = sw_ret_base_vol < 0.01 and sw_ret_hw_vol < 0.01
    if not sw_ret_ok:
        ok = False
    print(f"  [{'PASS' if sw_ret_ok else 'FAIL'}] SwitchRetainer_Asm <-> Base/Switch: base={sw_ret_base_vol:.4f}, sw={sw_ret_hw_vol:.4f} mm^3")

    # Probe solid retaining wall flanking the 5.2 mm slider slot (Y = sw_y ± 3.6, X = 50.0..50.5)
    wall_probe_vol = 0.0
    probe_x = p.sw_wall_thin_x + p.sw_shoulder_depth + 0.25
    for sy in (-3.6, 3.6):
        probe = Location((probe_x, p.sw_y + sy, p.sw_center_z)) * Box(
            0.4, 1.2, 2.0, align=(Align.CENTER, Align.CENTER, Align.CENTER)
        )
        wall_probe_vol += _intersection_volume(probe, base)
    wall_ok = wall_probe_vol > 1.8
    if not wall_ok:
        ok = False
    print(f"  [{'PASS' if wall_ok else 'FAIL'}] PowerSwitch solid front retaining wall probe volume: {wall_probe_vol:.2f} mm^3")

    print(f"  [INFO] Load cell Z span: {lc_bb.min.Z:.2f} .. {lc_bb.max.Z:.2f} mm")
    return ok


def check_stl_manifold(stl_path: Path) -> bool:
    """Verify exported STL mesh is watertight and has positive volume."""
    mesh = trimesh.load_mesh(stl_path, force="mesh")
    wt = bool(mesh.is_watertight)
    vol = float(mesh.volume) if wt else 0.0
    status = "PASS" if (wt and vol > 0) else "FAIL"
    print(f"  [{status}] {stl_path.name}: watertight={wt}, volume={vol/1000:.2f} cm^3, faces={len(mesh.faces)}")
    return wt and vol > 0


def main() -> int:
    parser = argparse.ArgumentParser(description="Generate Companion C3 Scale 3D enclosure files.")
    parser.add_argument("--touch", choices=["hw763", "blue_24x24"], default="hw763", help="Touch module option")
    parser.add_argument("--no-c3-usbc", action="store_true", help="Omit ESP32-C3 USB-C wall cutout")
    parser.add_argument("--skip-check", action="store_true", help="Skip boolean interference checks")
    parser.add_argument("--check-only", action="store_true", help="Run checks without writing output files")
    parser.add_argument("--qa-meshes", action="store_true", help="Export temporary assembly/mockup STLs for Blender QA")
    parser.add_argument(
        "--out-dir",
        type=Path,
        default=Path(__file__).parent / "output",
        help="Output directory for STL/STEP files",
    )
    args = parser.parse_args()

    p = ScaleParams(
        touch_option=args.touch,
        expose_c3_usbc=not args.no_c3_usbc,
    )

    print("Building enclosure parts and hardware mockups...")
    base = build_base_chassis(p)
    bezel_asm = build_front_bezel_asm(p)
    pan_asm = build_weighing_pan_asm(p)
    bezel_print = build_front_bezel(p)
    pan_print = build_weighing_pan(p)
    sw_ret_asm = build_switch_retainer_asm(p)
    retainers = build_retainers_and_spacers(p)
    mockups = build_all_mockups(p)

    if not args.skip_check:
        ok = run_verification(p, base, bezel_asm, pan_asm, sw_ret_asm, mockups)
        if not ok:
            print("\nERROR: Verification failed! See failures above.")
            return 1

    if args.check_only:
        print("\nCheck-only run completed successfully.")
        return 0

    out_dir: Path = args.out_dir
    out_dir.mkdir(parents=True, exist_ok=True)

    exports = {
        "base_chassis": base,
        "front_bezel": bezel_print,
        "weighing_pan": pan_print,
        "retainers_and_spacers": retainers,
    }

    print(f"\nExporting STL & STEP files to {out_dir} ...")
    stl_ok = True
    for name, shape in exports.items():
        stl_path = out_dir / f"{name}.stl"
        step_path = out_dir / f"{name}.step"
        export_stl(shape, str(stl_path), tolerance=0.02, angular_tolerance=0.1)
        export_step(shape, str(step_path))
        if not check_stl_manifold(stl_path):
            stl_ok = False

    # Also export assembly-oriented enclosure + hardware STEP for CAD/slicer inspection
    asm_children = [base, bezel_asm, pan_asm] + list(mockups.values())
    full_asm = Compound(children=asm_children)
    full_asm.label = "CompanionC3Scale_FullAssembly"
    export_step(full_asm, str(out_dir / "full_assembly.step"))
    print("  [PASS] full_assembly.step exported.")

    if args.qa_meshes:
        qa_dir = out_dir / "_qa_meshes"
        qa_dir.mkdir(parents=True, exist_ok=True)
        export_stl(bezel_asm, str(qa_dir / "front_bezel_asm.stl"), tolerance=0.02, angular_tolerance=0.1)
        export_stl(pan_asm, str(qa_dir / "weighing_pan_asm.stl"), tolerance=0.02, angular_tolerance=0.1)
        export_stl(sw_ret_asm, str(qa_dir / "switch_retainer_asm.stl"), tolerance=0.02, angular_tolerance=0.1)
        for hw_name, hw_shape in mockups.items():
            export_stl(hw_shape, str(qa_dir / f"{hw_name}.stl"), tolerance=0.02, angular_tolerance=0.1)
        print(f"  [INFO] QA meshes exported to {qa_dir}")

    if not stl_ok:
        print("\nERROR: One or more STL meshes failed watertight check!")
        return 1

    print("\nAll parts generated and verified cleanly.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
