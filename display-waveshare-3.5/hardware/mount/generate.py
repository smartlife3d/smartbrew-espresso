"""CLI generator, automated B-Rep collision checker, and STL/STEP exporter."""

from __future__ import annotations

import argparse
from pathlib import Path
import trimesh
from build123d import Compound, Part, Pos, Rot, export_step, export_stl

from hardware_mockups import (
    build_display_mockup,
    build_lelit_top_mockup,
    build_usbc_90deg_mockup,
    build_usbc_straight_mockup,
)
from mount import (
    build_rear_retainer_cover,
    build_slim_front_pod,
    build_top_stand,
    orient_cover_for_print,
    orient_pod_for_print,
    orient_stand_for_print,
    pod_to_world_loc,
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


def _check_group(label: str, printed: dict[str, Part], mockups: dict[str, Part | Compound]) -> bool:
    ok = True
    print(f"\n=== {label} ===")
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
    return ok


def run_verification(
    p: MountParams,
    pod_local: Part,
    cover_local: Part,
    disp_local: Compound,
    usbc_local: Compound,
    usbc_straight_local: Compound,
    stand_world: Part,
    top_world: Part,
) -> bool:
    ok = True
    w_loc = pod_to_world_loc(p)
    flip = Pos(0.0, 0.0, p.pod_center_z) * Rot(0, 180, 0) * Pos(0.0, 0.0, -p.pod_center_z)

    pod_r = w_loc * pod_local
    cover_r = w_loc * cover_local
    disp_r = w_loc * disp_local
    usbc_r = w_loc * usbc_local
    usbc_s_r = w_loc * usbc_straight_local

    pod_l = w_loc * (flip * pod_local)
    cover_l = w_loc * (flip * cover_local)
    disp_l = w_loc * (flip * disp_local)
    usbc_l = w_loc * (flip * usbc_local)
    usbc_s_l = w_loc * (flip * usbc_straight_local)

    print("\n=== Automated B-Rep Verification — Waveshare 3.5B Bolted 12° Stand ===")
    print(
        f"Pod: {p.cowl_x_max - p.pod_x_min:.2f} x {p.pod_h:.2f} x {-p.pod_front_y + p.cover_back_y:.2f} mm | "
        f"Stand base: {p.stand_base_w:.1f} x {p.stand_base_y_max - p.stand_base_y_min:.1f} mm | "
        f"Tilt: {p.stand_tilt_deg:.1f}° | Mount: 2x M2x6 + 2x pins"
    )

    ok &= _check_group(
        "Static Interference — USB-RIGHT (default)",
        {"SlimFrontPod": pod_r, "RearRetainerCover": cover_r, "TopStand": stand_world},
        {
            "Waveshare_35B_Display": disp_r,
            "USBC_90deg_Adapter": usbc_r,
            "USBC_Straight_Cable": usbc_s_r,
            "Lelit_Top_Surface": top_world,
        },
    )
    ok &= _check_group(
        "Static Interference — USB-LEFT (180°-flipped)",
        {"SlimFrontPod_L": pod_l, "RearRetainerCover_L": cover_l, "TopStand": stand_world},
        {
            "Waveshare_35B_Display_L": disp_l,
            "USBC_90deg_Adapter_L": usbc_l,
            "USBC_Straight_Cable_L": usbc_s_l,
            "Lelit_Top_Surface": top_world,
        },
    )

    # Clearances
    pod_min_z = pod_r.bounding_box().min.Z
    pod_max_z = pod_r.bounding_box().max.Z
    usb_min_z = usbc_r.bounding_box().min.Z
    usb_l_min_z = usbc_l.bounding_box().min.Z
    disp_bb = disp_local.bounding_box()
    usb_bb = usbc_local.bounding_box()
    cham_x_max = p.cowl_x_max - 2.40
    bar_front_y = p.cover_front_y - p.cover_mount_bar_depth
    open_y_depth = p.pod_back_y - (p.pod_front_y + p.front_bezel_t)

    print("\n=== Clearance Summary ===")
    print(f"  [INFO] Display bore WxH        = {p.bore_w:.2f} x {p.bore_h:.2f} mm (glass {p.glass_w:.2f} x {p.glass_h:.2f} mm)")
    print(f"  [INFO] Optional camera rear Y  = {disp_bb.max.Y:.2f} mm (bar front = {bar_front_y:.2f} mm, gap = {bar_front_y - disp_bb.max.Y:.2f} mm)")
    print(f"  [INFO] Cover front Y           = {p.cover_front_y:.2f} mm (gap to camera = {p.cover_front_y - disp_bb.max.Y:.2f} mm)")
    print(f"  [INFO] USB-C adapter X span    = {usb_bb.min.X:.2f} .. {usb_bb.max.X:.2f} mm (cowl inner={cham_x_max:.2f}, cover notch={p.cover_usbc_notch_x_min:.2f})")
    print(f"  [INFO] USB-C chamber Y depth   = {open_y_depth:.2f} mm open (adapter flush at cover_back_y={p.cover_back_y:.2f} mm)")
    print(f"  [INFO] World pod Z span        = {pod_min_z:.2f} .. {pod_max_z:.2f} mm (base top = {p.stand_base_t:.2f} mm)")
    print(f"  [INFO] World USB-C min Z       = R:{usb_min_z:.2f} mm / L:{usb_l_min_z:.2f} mm (top surface = 0.00 mm)")

    base_clr_ok = pod_min_z > p.stand_base_t
    usb_clr_ok = usb_min_z > 10.0 and usb_l_min_z > 10.0
    cam_clr_ok = (bar_front_y - disp_bb.max.Y) >= 0.40
    print(f"  [{'PASS' if base_clr_ok else 'FAIL'}] Pod clears stand base plate: {pod_min_z - p.stand_base_t:.2f} mm")
    print(f"  [{'PASS' if usb_clr_ok else 'FAIL'}] USB-C adapter clears machine top (>10 mm): R={usb_min_z:.2f}, L={usb_l_min_z:.2f} mm")
    print(f"  [{'PASS' if cam_clr_ok else 'FAIL'}] Optional camera clears cover mount bar (>=0.40 mm): {bar_front_y - disp_bb.max.Y:.2f} mm")
    ok &= base_clr_ok and usb_clr_ok and cam_clr_ok

    # Kinematic bolt-on pin-engagement check along tilted -Y normal
    print("\n=== Kinematic Stand Bolt-On Path (Pod + Cover -> TopStand) ===")
    for label, c_src, p_src in [("USB-RIGHT", cover_local, pod_local), ("USB-LEFT", flip * cover_local, flip * pod_local)]:
        for dy in (10.0, 5.0, 2.0, 1.0, 0.0):
            shifted_cover = w_loc * (Pos(0.0, -dy, 0.0) * c_src)
            shifted_pod = w_loc * (Pos(0.0, -dy, 0.0) * p_src)
            vc = _intersection_volume(stand_world, shifted_cover)
            vp = _intersection_volume(stand_world, shifted_pod)
            st = "PASS" if (vc < 0.01 and vp < 0.01) else "FAIL"
            if vc >= 0.01 or vp >= 0.01:
                ok = False
            print(f"  [{st}] {label} (dy_local={dy:4.1f}): cover={vc:.4f}, pod={vp:.4f} mm^3")

    # Kinematic display drop-in verification into pod (local coords)
    print("\n=== Kinematic Display Drop-In Verification (Pod) ===")
    for dy in (20.0, 12.0, 6.0, 2.0, 0.0):
        vol = _intersection_volume(pod_local, Pos(0.0, dy, 0.0) * disp_local)
        status = "PASS" if vol < 0.01 else "FAIL"
        if vol >= 0.01:
            ok = False
        print(f"  [{status}] Display (dy={dy:4.1f}) <-> SlimFrontPod: {vol:.4f} mm^3")

    # Kinematic straight USB-C cable insertion through +X side port into assembled pod + cover
    print("\n=== Kinematic Straight USB-C Cable Insertion (Side Port) ===")
    for dx in (25.0, 15.0, 8.0, 3.0, 0.0):
        shifted = Pos(dx, 0.0, 0.0) * usbc_straight_local
        vp = _intersection_volume(pod_local, shifted)
        vc = _intersection_volume(cover_local, shifted)
        status = "PASS" if (vp < 0.01 and vc < 0.01) else "FAIL"
        if vp >= 0.01 or vc >= 0.01:
            ok = False
        print(f"  [{status}] StraightUSB (dx={dx:4.1f}): pod={vp:.4f}, cover={vc:.4f} mm^3")

    return ok


def check_watertight(stl_path: Path) -> bool:
    mesh = trimesh.load_mesh(stl_path)
    wt = bool(mesh.is_watertight)
    zmin = float(mesh.bounds[0][2])
    z_ok = abs(zmin) < 1e-3
    ok = wt and z_ok
    print(f"  [{'PASS' if ok else 'FAIL'}] {stl_path.name}: watertight={wt}, tris={len(mesh.faces)}, extents={mesh.extents.round(2)}, zmin={zmin:.3f}")
    return ok


def main() -> int:
    parser = argparse.ArgumentParser(description="Generate Waveshare 3.5B Landscape Lelit top-of-machine stand.")
    parser.add_argument("--check-only", action="store_true")
    parser.add_argument("--qa-meshes", action="store_true")
    args = parser.parse_args()

    p = MountParams()
    print("Building parametric B-Rep geometry...")
    pod_local = build_slim_front_pod(p)
    cover_local = build_rear_retainer_cover(p)
    disp_local = build_display_mockup(p)
    usbc_local = build_usbc_90deg_mockup(p)
    usbc_straight_local = build_usbc_straight_mockup(p)
    stand_world = build_top_stand(p)
    top_world = build_lelit_top_mockup(p)

    ok = run_verification(p, pod_local, cover_local, disp_local, usbc_local, usbc_straight_local, stand_world, top_world)
    if args.check_only:
        return 0 if ok else 1

    out_dir = Path(__file__).parent / "output"
    out_dir.mkdir(parents=True, exist_ok=True)

    pod_print = orient_pod_for_print(pod_local)
    cover_print = orient_cover_for_print(cover_local)
    stand_print = orient_stand_for_print(stand_world)

    print("\n=== Exporting Print-Ready STLs & STEPs ===")
    for name, shape in [
        ("slim_front_pod", pod_print),
        ("rear_retainer_cover", cover_print),
        ("top_stand", stand_print),
    ]:
        stl_p = out_dir / f"{name}.stl"
        step_p = out_dir / f"{name}.step"
        export_stl(shape, str(stl_p))
        export_step(shape, str(step_p))
        if not check_watertight(stl_p):
            ok = False

    w_loc = pod_to_world_loc(p)
    flip = Pos(0.0, 0.0, p.pod_center_z) * Rot(0, 180, 0) * Pos(0.0, 0.0, -p.pod_center_z)
    pod_w = w_loc * pod_local
    cover_w = w_loc * cover_local
    disp_w = w_loc * disp_local
    usbc_w = w_loc * usbc_local

    asm_compound = Compound(
        label="Waveshare_35B_Top_Stand_Assembly",
        children=[pod_w, cover_w, stand_world, disp_w, usbc_w, top_world],
    )
    export_step(asm_compound, str(out_dir / "full_assembly.step"))
    print(f"  [OK] Exported {out_dir / 'full_assembly.step'}")

    if args.qa_meshes:
        qa_dir = out_dir / "_qa_meshes"
        qa_dir.mkdir(parents=True, exist_ok=True)
        meshes = {
            "pod_world": pod_w,
            "cover_world": cover_w,
            "stand_asm": stand_world,
            "display_world": disp_w,
            "usbc_world": usbc_w,
            "top_mock": top_world,
            "pod_left_world": w_loc * (flip * pod_local),
            "cover_left_world": w_loc * (flip * cover_local),
            "display_left_world": w_loc * (flip * disp_local),
            "usbc_left_world": w_loc * (flip * usbc_local),
            "pod_local": pod_local,
            "cover_local": cover_local,
            "display_local": disp_local,
            "usbc_local": usbc_local,
            "usbc_straight_world": w_loc * usbc_straight_local,
            "usbc_straight_local": usbc_straight_local,
        }
        for name, shape in meshes.items():
            export_stl(shape, str(qa_dir / f"{name}.stl"))
        print(f"  [OK] Exported Blender QA meshes to {qa_dir}")

    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
