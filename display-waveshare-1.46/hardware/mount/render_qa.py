"""Headless Blender QA renderer for the Waveshare 1.46" enclosed Lelit Elizabeth front mount."""

from __future__ import annotations

import math
from pathlib import Path
import bpy
from mathutils import Vector


BASE_DIR = Path(__file__).parent
OUT_DIR = BASE_DIR / "output"
QA_DIR = OUT_DIR / "_qa_meshes"
RENDER_DIR = OUT_DIR / "renders"


def clear_scene() -> None:
    bpy.ops.wm.read_factory_settings(use_empty=True)


def make_mat(name: str, rgba: tuple[float, float, float, float], roughness: float = 0.45, metallic: float = 0.0):
    mat = bpy.data.materials.new(name=name)
    mat.use_nodes = True
    bsdf = mat.node_tree.nodes.get("Principled BSDF")
    if bsdf:
        bsdf.inputs["Base Color"].default_value = rgba
        bsdf.inputs["Roughness"].default_value = roughness
        bsdf.inputs["Metallic"].default_value = metallic
    return mat


def import_stl(path: Path, name: str, mat, loc=(0.0, 0.0, 0.0), rot=(0.0, 0.0, 0.0)):
    bpy.ops.wm.stl_import(filepath=str(path))
    obj = bpy.context.selected_objects[0]
    obj.name = name
    obj.location = loc
    obj.rotation_euler = tuple(math.radians(a) for a in rot)
    obj.data.materials.clear()
    obj.data.materials.append(mat)
    return obj


def setup_world_and_lights() -> None:
    scene = bpy.context.scene
    scene.render.engine = "BLENDER_EEVEE"
    scene.render.resolution_x = 1280
    scene.render.resolution_y = 900
    scene.render.resolution_percentage = 100
    scene.render.image_settings.file_format = "PNG"

    world = bpy.data.worlds.new("StudioWorld")
    scene.world = world
    world.use_nodes = True
    bg = world.node_tree.nodes.get("Background")
    if bg:
        bg.inputs["Color"].default_value = (0.90, 0.92, 0.94, 1.0)
        bg.inputs["Strength"].default_value = 0.75

    def add_light(name, ltype, energy, loc, rot_deg, size=220.0):
        ldata = bpy.data.lights.new(name=name, type=ltype)
        ldata.energy = energy
        if hasattr(ldata, "size"):
            ldata.size = size
        lobj = bpy.data.objects.new(name, ldata)
        bpy.context.collection.objects.link(lobj)
        lobj.location = loc
        lobj.rotation_euler = tuple(math.radians(a) for a in rot_deg)

    add_light("KeyLight", "AREA", 160000.0, (-150.0, -210.0, 170.0), (52.0, 0.0, -36.0), size=260.0)
    add_light("FillLight", "AREA", 95000.0, (200.0, -140.0, 120.0), (60.0, 0.0, 50.0), size=300.0)
    add_light("RimLight", "AREA", 85000.0, (0.0, 210.0, 160.0), (-52.0, 0.0, 180.0), size=280.0)


def point_camera(loc: tuple[float, float, float], target: tuple[float, float, float], lens: float = 52.0) -> None:
    cam_data = bpy.data.cameras.new("QACam")
    cam_data.lens = lens
    cam_data.clip_start = 0.5
    cam_data.clip_end = 5000.0
    cam = bpy.data.objects.new("QACam", cam_data)
    bpy.context.collection.objects.link(cam)
    cam.location = loc
    direction = Vector(target) - Vector(loc)
    cam.rotation_euler = direction.to_track_quat("-Z", "Y").to_euler()
    bpy.context.scene.camera = cam


def render_to(filename: str) -> None:
    RENDER_DIR.mkdir(parents=True, exist_ok=True)
    bpy.context.scene.render.filepath = str(RENDER_DIR / filename)
    bpy.ops.render.render(write_still=True)


def build_materials() -> dict[str, object]:
    return {
        "pod": make_mat("PodPETG", (0.14, 0.16, 0.19, 1.0), roughness=0.40),
        "cover": make_mat("CoverPETG", (0.24, 0.27, 0.31, 1.0), roughness=0.42),
        "hook": make_mat("HookPETG", (0.90, 0.44, 0.10, 1.0), roughness=0.40),
        "rim": make_mat("LelitBlack", (0.06, 0.065, 0.075, 1.0), roughness=0.35, metallic=0.45),
        "glass": make_mat("DisplayGlass", (0.03, 0.06, 0.10, 1.0), roughness=0.08, metallic=0.15),
        "usb": make_mat("USBAdapter", (0.32, 0.35, 0.40, 1.0), roughness=0.32, metallic=0.65),
    }


def load_asm(mats, include_rim=True, offsets=None):
    offsets = offsets or {}
    import_stl(QA_DIR / "pod_asm.stl", "Pod", mats["pod"], loc=offsets.get("pod", (0, 0, 0)))
    import_stl(QA_DIR / "cover_asm.stl", "Cover", mats["cover"], loc=offsets.get("cover", (0, 0, 0)))
    import_stl(QA_DIR / "hook_l_asm.stl", "HookL", mats["hook"], loc=offsets.get("hook_l", (0, 0, 0)))
    import_stl(QA_DIR / "hook_r_asm.stl", "HookR", mats["hook"], loc=offsets.get("hook_r", (0, 0, 0)))
    import_stl(QA_DIR / "display_mock.stl", "Display", mats["glass"], loc=offsets.get("display", (0, 0, 0)))
    import_stl(QA_DIR / "usbc_mock.stl", "USBC90", mats["usb"], loc=offsets.get("usb", (0, 0, 0)))
    if include_rim:
        import_stl(QA_DIR / "rim_mock.stl", "LelitRim", mats["rim"])


def render_all() -> None:
    # 1. Mounted Front 3/4 view (proves ZERO cable/plug visible from front!)
    clear_scene()
    setup_world_and_lights()
    mats = build_materials()
    load_asm(mats, include_rim=True)
    point_camera((-78.0, -155.0, 26.0), (0.0, 0.0, -16.0), lens=50.0)
    render_to("01_mounted_front_34.png")

    # 2. Side close-up (tight 2.2 x 7.8 mm lip grip + enclosed cowl + rear cable exit)
    clear_scene()
    setup_world_and_lights()
    mats = build_materials()
    load_asm(mats, include_rim=True)
    point_camera((-118.0, -4.0, 4.0), (0.0, 2.0, -2.0), lens=62.0)
    render_to("02_mounted_side_closeup.png")

    # 3. Exploded Assembly
    clear_scene()
    setup_world_and_lights()
    mats = build_materials()
    load_asm(
        mats,
        include_rim=False,
        offsets={
            "pod": (0.0, -34.0, 0.0),
            "display": (0.0, 0.0, 0.0),
            "usb": (0.0, 12.0, 18.0),
            "cover": (0.0, 38.0, 0.0),
            "hook_l": (-18.0, 62.0, 10.0),
            "hook_r": (18.0, 62.0, 10.0),
        },
    )
    point_camera((-115.0, -125.0, 48.0), (0.0, 16.0, -14.0), lens=44.0)
    render_to("03_exploded_assembly.png")

    # 4. Rear Detail (enclosed cowl USB-C exit, speaker grille, tight U-hooks, M2 CSK holes)
    clear_scene()
    setup_world_and_lights()
    mats = build_materials()
    load_asm(mats, include_rim=False)
    point_camera((72.0, 118.0, 28.0), (0.0, -4.0, -18.0), lens=50.0)
    render_to("04_rear_detail.png")

    # 5. Print Plate (exact support-free orientations flat on Z = 0)
    clear_scene()
    setup_world_and_lights()
    mats = build_materials()
    plate_mat = make_mat("BuildPlate", (0.76, 0.79, 0.82, 1.0), roughness=0.75)
    bpy.ops.mesh.primitive_plane_add(size=240.0, location=(0.0, 0.0, -0.05))
    bpy.context.active_object.data.materials.append(plate_mat)
    import_stl(OUT_DIR / "slim_front_pod.stl", "PodPrint", mats["pod"], loc=(-36.0, 0.0, 0.0))
    import_stl(OUT_DIR / "rear_retainer_cover.stl", "CoverPrint", mats["cover"], loc=(34.0, -8.0, 0.0))
    import_stl(OUT_DIR / "lelit_edge_hook.stl", "Hook1Print", mats["hook"], loc=(22.0, 38.0, 0.0))
    import_stl(OUT_DIR / "lelit_edge_hook.stl", "Hook2Print", mats["hook"], loc=(46.0, 38.0, 0.0))
    point_camera((-15.0, -145.0, 155.0), (4.0, 6.0, 6.0), lens=48.0)
    render_to("05_print_plate.png")

    # 6. Hook Insertion View (empty pod from rear, showing keyhole entry bay & slide-up path)
    clear_scene()
    setup_world_and_lights()
    mats = build_materials()
    import_stl(QA_DIR / "pod_asm.stl", "Pod", mats["pod"])
    import_stl(QA_DIR / "hook_l_asm.stl", "HookL_In", mats["hook"], loc=(0.0, 10.0, -12.9))
    import_stl(QA_DIR / "hook_r_asm.stl", "HookR_Seated", mats["hook"], loc=(0.0, 0.0, 0.0))
    point_camera((-62.0, 122.0, 2.0), (0.0, -6.0, -16.0), lens=50.0)
    render_to("06_hook_insertion.png")

    print("All 6 QA renders saved to", RENDER_DIR)


if __name__ == "__main__":
    render_all()
