"""CLI generator, automated B-Rep collision checker, and STL/STEP exporter."""

from __future__ import annotations

import argparse
from pathlib import Path
import trimesh
from build123d import Compound, Part, Pos, export_step, export_stl

from hardware_mockups import build_display_mockup, build_lelit_rim_mockup, build_usbc_90deg_mockup
from mount import (
    build_lelit_edge_hook,
    build_rear_retainer_cover,
    build_slim_front_pod,
    orient_cover_for_print,
    orient_hook_for_print,
    orient_pod_for_print,
)
from params import MountParams


def _intersection_volume(a: Part | Compound, b: Part | Compound) -> float:
    inter = a & b
    if inter is None:
        return 0.0
    solids = inter.solids() if hasattr(inter, "solids") else []
    if not solids:
        return 0.0
    return float(sum(s.volume for s in solids))


def run_verification(
    p: MountParams,
    printed: dict[str, Part],
    mockups: dict[str, Part | Compound],
) -> bool:
    ok = True
    print("\n=== Automated B-Rep Interference & Clearance Verification ===")
    print(
        f"Pod: OD={p.pod_od:.1f} mm, depth={p.pod_depth:.1f} mm | "
        f"Rim: thick={p.rim_width:.2f} mm, maxH={p.rim_height:.2f} mm | "
        f"Hook slot: {p.hook_slot_top_w:.2f}->{p.hook_slot_bot_w:.2f} mm (drop {p.hook_inner_drop:.2f} mm)"
    )

    p_names = list(printed.keys())
    for i in range(len(p_names)):
        for j in range(i + 1, len(p_names)):
            n1, n2 = p_names[i], p_names[j]
            vol = _intersection_volume(printed[n1], printed[n2])
            status = "PASS" if vol < 0.01 else "FAIL"
            if vol >= 0.01:
                ok = False
            print(f"  [{status}] {n1} <-> {n2}: intersection = {vol:.4f} mm^3")

    for hw_name, hw_shape in mockups.items():
        for p_name, p_shape in printed.items():
            vol = _intersection_volume(hw_shape, p_shape)
            status = "PASS" if vol < 0.01 else "FAIL"
            if vol >= 0.01:
                ok = False
            print(f"  [{status}] {hw_name} <-> {p_name}: intersection = {vol:.4f} mm^3")

    rim_usb_vol = _intersection_volume(mockups["Lelit_Front_Rim"], mockups["USBC_90deg_Adapter"])
    print(f"  [{'PASS' if rim_usb_vol < 0.01 else 'FAIL'}] Lelit_Front_Rim <-> USBC_90deg_Adapter: {rim_usb_vol:.4f} mm^3")
    if rim_usb_vol >= 0.01:
        ok = False

    disp_bb = mockups["Waveshare_146_Display"].bounding_box()
    usb_bb = mockups["USBC_90deg_Adapter"].bounding_box()
    bump_y_front = p.cover_front_y - p.right_bump_h
    right_back_y = p.pod_front_y + p.front_bezel_t + 0.05 + p.right_side_t
    print(f"  [INFO] Display bore dia      = {p.display_bore_dia:.2f} mm (screen dia = {p.glass_dia:.2f} mm)")
    print(f"  [INFO] Display glass front Y = {disp_bb.min.Y:.2f} mm (pod front = {p.pod_front_y:.2f} mm)")
    print(f"  [INFO] Display PCB rear Y    = {disp_bb.max.Y:.2f} mm (cover front = {p.cover_front_y:.2f} mm)")
    print(f"  [INFO] Right bump front Y    = {bump_y_front:.2f} mm vs right back Y = {right_back_y:.2f} mm (gap = {bump_y_front - right_back_y:.2f} mm)")
    print(f"  [INFO] USB-C adapter Z span  = {usb_bb.min.Z:.2f} .. {usb_bb.max.Z:.2f} mm (rim top = 0.00 mm, cowl roof inner = {p.cowl_top_z - p.cowl_roof_t:.2f} mm)")
    print(f"  [INFO] Cowl chamber clear W  = {p.usbc_chamber_w:.2f} mm (adapter W = {p.usbc_adapter_w:.2f} mm, {(p.usbc_chamber_w - p.usbc_adapter_w) * 0.5:.2f} mm/side)")

    # 2-stage kinematic assembly check: insert hook from rear (+Y) at hook_insert_dz, then slide UP (+Z)
    print("\n=== Kinematic Hook Assembly Path Verification (Pod Only) ===")
    pod = printed["SlimFrontPod"]
    dz0 = p.hook_insert_dz
    for h_name in ("LelitEdgeHook_L", "LelitEdgeHook_R"):
        hk = printed[h_name]
        for dy in (12.0, 8.0, 4.0, 2.0, 0.0):
            vol = _intersection_volume(pod, Pos(0.0, dy, dz0) * hk)
            status = "PASS" if vol < 0.01 else "FAIL"
            if vol >= 0.01:
                ok = False
            print(f"  [{status}] {h_name} Stage 1 (dy={dy:4.1f}, dz={dz0:5.1f}): {vol:.4f} mm^3")
        for dz in (dz0, -10.0, -7.5, -5.0, -2.5, 0.0):
            vol = _intersection_volume(pod, Pos(0.0, 0.0, dz) * hk)
            status = "PASS" if vol < 0.01 else "FAIL"
            if vol >= 0.01:
                ok = False
            print(f"  [{status}] {h_name} Stage 2 (dy= 0.0, dz={dz:5.1f}): {vol:.4f} mm^3")

    # Kinematic display drop-in verification: slide stepped Ø44.75 display straight in from rear (+Y)
    print("\n=== Kinematic Display Drop-In Verification (Ø44.75 x 10.02/12.20 mm) ===")
    disp = mockups["Waveshare_146_Display"]
    for dy in (20.0, 14.0, 8.0, 4.0, 2.0, 0.0):
        moved_disp = Pos(0.0, dy, 0.0) * disp
        for target_name in ("SlimFrontPod", "LelitEdgeHook_L", "LelitEdgeHook_R"):
            vol = _intersection_volume(printed[target_name], moved_disp)
            status = "PASS" if vol < 0.01 else "FAIL"
            if vol >= 0.01:
                ok = False
            print(f"  [{status}] Display (dy={dy:4.1f}) <-> {target_name}: {vol:.4f} mm^3")
    return ok


def check_watertight(stl_path: Path) -> bool:
    mesh = trimesh.load_mesh(stl_path)
    wt = bool(mesh.is_watertight)
    print(f"  [{'PASS' if wt else 'FAIL'}] {stl_path.name}: watertight={wt}, tris={len(mesh.faces)}, extents={mesh.extents.round(2)}")
    return wt


def main() -> int:
    parser = argparse.ArgumentParser(description="Generate Waveshare 1.46\" enclosed Lelit Elizabeth front-edge mount.")
    parser.add_argument("--check-only", action="store_true", help="Run B-Rep interference checks only.")
    parser.add_argument("--qa-meshes", action="store_true", help="Export assembly-coord STLs for Blender QA.")
    parser.add_argument("--rim-width", type=float, default=None, help="Override Lelit front edge thickness (mm).")
    parser.add_argument("--rim-height", type=float, default=None, help="Override Lelit front edge max height (mm).")
    parser.add_argument("--hook-drop", type=float, default=None, help="Override hook inner jaw drop (mm).")
    args = parser.parse_args()

    p = MountParams()
    if args.rim_width is not None:
        p.rim_width = args.rim_width
        p.hook_slot_top_w = args.rim_width + 0.16
        p.hook_slot_bot_w = args.rim_width + 0.04
    if args.rim_height is not None:
        p.rim_height = args.rim_height
    if args.hook_drop is not None:
        p.hook_inner_drop = args.hook_drop

    print("Building parametric B-Rep geometry...")
    pod_asm = build_slim_front_pod(p)
    cover_asm = build_rear_retainer_cover(p)
    hook_l_asm = build_lelit_edge_hook(p, side=-1)
    hook_r_asm = build_lelit_edge_hook(p, side=1)

    display_mock = build_display_mockup(p)
    usbc_mock = build_usbc_90deg_mockup(p)
    rim_mock = build_lelit_rim_mockup(p)

    printed = {
        "SlimFrontPod": pod_asm,
        "RearRetainerCover": cover_asm,
        "LelitEdgeHook_L": hook_l_asm,
        "LelitEdgeHook_R": hook_r_asm,
    }
    mockups = {
        "Waveshare_146_Display": display_mock,
        "USBC_90deg_Adapter": usbc_mock,
        "Lelit_Front_Rim": rim_mock,
    }

    ok = run_verification(p, printed, mockups)
    if args.check_only:
        return 0 if ok else 1

    out_dir = Path(__file__).parent / "output"
    out_dir.mkdir(parents=True, exist_ok=True)

    pod_print = orient_pod_for_print(pod_asm)
    cover_print = orient_cover_for_print(cover_asm)
    hook_print = orient_hook_for_print(hook_l_asm)

    print("\n=== Exporting Print-Ready STLs & STEPs ===")
    for name, shape in [
        ("slim_front_pod", pod_print),
        ("rear_retainer_cover", cover_print),
        ("lelit_edge_hook", hook_print),
    ]:
        stl_p = out_dir / f"{name}.stl"
        step_p = out_dir / f"{name}.step"
        export_stl(shape, str(stl_p))
        export_step(shape, str(step_p))
        if not check_watertight(stl_p):
            ok = False

    asm_compound = Compound(
        label="Waveshare_146_Lelit_Mount_Assembly",
        children=[pod_asm, cover_asm, hook_l_asm, hook_r_asm, display_mock, usbc_mock, rim_mock],
    )
    export_step(asm_compound, str(out_dir / "full_assembly.step"))
    print(f"  [OK] Exported {out_dir / 'full_assembly.step'}")

    if args.qa_meshes:
        qa_dir = out_dir / "_qa_meshes"
        qa_dir.mkdir(parents=True, exist_ok=True)
        for name, shape in [
            ("pod_asm", pod_asm),
            ("cover_asm", cover_asm),
            ("hook_l_asm", hook_l_asm),
            ("hook_r_asm", hook_r_asm),
            ("display_mock", display_mock),
            ("usbc_mock", usbc_mock),
            ("rim_mock", rim_mock),
        ]:
            export_stl(shape, str(qa_dir / f"{name}.stl"))
        print(f"  [OK] Exported Blender QA meshes to {qa_dir}")

    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
