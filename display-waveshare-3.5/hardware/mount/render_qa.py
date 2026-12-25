"""Headless Blender QA render script for the Waveshare 3.5B Landscape Lelit Elizabeth mount."""

from __future__ import annotations

from pathlib import Path
import bpy
from mathutils import Vector

HERE = Path(__file__).resolve().parent
QA_DIR = HERE / "output" / "_qa_meshes"
OUT_DIR = HERE / "output" / "renders"
OUT_DIR.mkdir(parents=True, exist_ok=True)


def clear_scene():
    bpy.ops.wm.read_factory_settings(use_empty=True)


def make_mat(name: str, rgba: tuple[float, float, float, float], metallic=0.0, roughness=0.45):
    mat = bpy.data.materials.new(name=name)
    mat.use_nodes = True
    bsdf = mat.node_tree.nodes.get("Principled BSDF")
    bsdf.inputs["Base Color"].default_value = rgba
    bsdf.inputs["Metallic"].default_value = metallic
    bsdf.inputs["Roughness"].default_value = roughness
    return mat


def import_stl(path: Path, name: str, mat, offset=(0.0, 0.0, 0.0)):
    bpy.ops.wm.stl_import(filepath=str(path))
    obj = bpy.context.selected_objects[0]
    obj.name = name
    obj.location = Vector(offset)
    if obj.data.materials:
        obj.data.materials[0] = mat
    else:
        obj.data.materials.append(mat)
    return obj


def setup_studio(engine="BLENDER_EEVEE"):
    scene = bpy.context.scene
    scene.render.engine = engine
    scene.render.resolution_x = 1280
    scene.render.resolution_y = 960
    scene.render.resolution_percentage = 100
    scene.render.image_settings.file_format = "PNG"

    world = bpy.data.worlds.new("Studio")
    scene.world = world
    world.use_nodes = True
    bg = world.node_tree.nodes.get("Background")
    bg.inputs["Color"].default_value = (0.34, 0.36, 0.40, 1.0)
    bg.inputs["Strength"].default_value = 0.9

    def add_area(name, loc, target, energy, size, color=(1, 1, 1)):
        data = bpy.data.lights.new(name, type="AREA")
        data.energy = energy
        data.size = size
        data.color = color
        obj = bpy.data.objects.new(name, data)
        bpy.context.collection.objects.link(obj)
        obj.location = Vector(loc)
        direction = Vector(target) - obj.location
        obj.rotation_euler = direction.to_track_quat("-Z", "Y").to_euler()

    add_area("Key", (-130, -195, 155), (0, 0, 28), 520000, 150, (1.0, 0.98, 0.95))
    add_area("Fill", (165, -125, 95), (0, 0, 28), 230000, 190, (0.88, 0.93, 1.0))
    add_area("Rim", (55, 185, 125), (0, 0, 28), 320000, 140, (1.0, 1.0, 1.0))


def point_camera(loc, target, lens=50.0):
    cam_data = bpy.data.cameras.new("Cam")
    cam_data.lens = lens
    cam_obj = bpy.data.objects.new("Cam", cam_data)
    bpy.context.collection.objects.link(cam_obj)
    bpy.context.scene.camera = cam_obj
    cam_obj.location = Vector(loc)
    direction = Vector(target) - cam_obj.location
    cam_obj.rotation_euler = direction.to_track_quat("-Z", "Y").to_euler()


def render_view(filename: str):
    bpy.context.scene.render.filepath = str(OUT_DIR / filename)
    bpy.ops.render.render(write_still=True)


def load_mats():
    return {
        "pod": make_mat("PETG_Matte", (0.14, 0.16, 0.19, 1.0), metallic=0.05, roughness=0.42),
        "cover": make_mat("Cover_Slate", (0.21, 0.24, 0.29, 1.0), metallic=0.05, roughness=0.45),
        "stand": make_mat("Stand_Amber", (0.85, 0.45, 0.10, 1.0), metallic=0.0, roughness=0.38),
        "display": make_mat("Glass_Display", (0.04, 0.10, 0.16, 1.0), metallic=0.25, roughness=0.14),
        "usbc": make_mat("USBC_Metal", (0.55, 0.58, 0.62, 1.0), metallic=0.65, roughness=0.28),
        "top": make_mat("Lelit_Top", (0.06, 0.06, 0.07, 1.0), metallic=0.38, roughness=0.50),
    }


def main():
    # 1. Mounted Front 3/4 view (USB-RIGHT default on top of Lelit Elizabeth)
    clear_scene()
    setup_studio()
    mats = load_mats()
    import_stl(QA_DIR / "pod_world.stl", "Pod", mats["pod"])
    import_stl(QA_DIR / "cover_world.stl", "Cover", mats["cover"])
    import_stl(QA_DIR / "stand_asm.stl", "Stand", mats["stand"])
    import_stl(QA_DIR / "display_world.stl", "Display", mats["display"])
    import_stl(QA_DIR / "usbc_world.stl", "USBC", mats["usbc"])
    import_stl(QA_DIR / "top_mock.stl", "Top", mats["top"])
    point_camera((128, -190, 96), (2, -4, 38), lens=48.0)
    render_view("01_mounted_front_34.png")

    # 2. Mounted Side Close-up (+X right side showing 12° tilt, tucked base & rear USB-C exit)
    clear_scene()
    setup_studio()
    mats = load_mats()
    import_stl(QA_DIR / "pod_world.stl", "Pod", mats["pod"])
    import_stl(QA_DIR / "cover_world.stl", "Cover", mats["cover"])
    import_stl(QA_DIR / "stand_asm.stl", "Stand", mats["stand"])
    import_stl(QA_DIR / "display_world.stl", "Display", mats["display"])
    import_stl(QA_DIR / "usbc_world.stl", "USBC", mats["usbc"])
    import_stl(QA_DIR / "top_mock.stl", "Top", mats["top"])
    point_camera((245, -14, 52), (2, 0, 40), lens=45.0)
    render_view("02_mounted_side_closeup.png")

    # 3. Exploded Assembly (local coords along Y, USB-C on +X right)
    clear_scene()
    setup_studio()
    mats = load_mats()
    import_stl(QA_DIR / "pod_local.stl", "Pod", mats["pod"], offset=(0, -48, 0))
    import_stl(QA_DIR / "display_local.stl", "Display", mats["display"], offset=(0, -14, 0))
    import_stl(QA_DIR / "usbc_local.stl", "USBC", mats["usbc"], offset=(34, 8, 0))
    import_stl(QA_DIR / "cover_local.stl", "Cover", mats["cover"], offset=(0, 36, 0))
    import_stl(QA_DIR / "stand_asm.stl", "Stand", mats["stand"], offset=(0, 88, -34))
    point_camera((175, -210, 120), (8, 16, 8), lens=42.0)
    render_view("03_exploded_assembly.png")

    # 4. Rear Detail (bolted skeleton stand, 48.4 mm open tool channel, 6 vents & right-side USB-C)
    clear_scene()
    setup_studio()
    mats = load_mats()
    import_stl(QA_DIR / "pod_world.stl", "Pod", mats["pod"])
    import_stl(QA_DIR / "cover_world.stl", "Cover", mats["cover"])
    import_stl(QA_DIR / "stand_asm.stl", "Stand", mats["stand"])
    import_stl(QA_DIR / "display_world.stl", "Display", mats["display"])
    import_stl(QA_DIR / "usbc_world.stl", "USBC", mats["usbc"])
    import_stl(QA_DIR / "top_mock.stl", "Top", mats["top"])
    point_camera((126, 182, 92), (2, 2, 38), lens=48.0)
    render_view("04_rear_detail.png")

    # 5. Print Plate (all 3 parts flat on Z = 0, zero supports: pod front-down, cover outer-down, stand base-down)
    clear_scene()
    setup_studio()
    mats = load_mats()
    import_stl(HERE / "output" / "slim_front_pod.stl", "Pod", mats["pod"], offset=(-105, 0, 0))
    import_stl(HERE / "output" / "rear_retainer_cover.stl", "Cover", mats["cover"], offset=(12, 0, 0))
    import_stl(HERE / "output" / "top_stand.stl", "Stand", mats["stand"], offset=(108, 0, 0))
    point_camera((0, -310, 250), (-2, 0, 10), lens=36.0)
    render_view("05_print_plate.png")

    # 6. USB-LEFT Reversibility (180°-flipped case bolted onto the exact same stand)
    clear_scene()
    setup_studio()
    mats = load_mats()
    import_stl(QA_DIR / "pod_left_world.stl", "PodL", mats["pod"])
    import_stl(QA_DIR / "cover_left_world.stl", "CoverL", mats["cover"])
    import_stl(QA_DIR / "stand_asm.stl", "Stand", mats["stand"])
    import_stl(QA_DIR / "display_left_world.stl", "DisplayL", mats["display"])
    import_stl(QA_DIR / "usbc_left_world.stl", "USBCL", mats["usbc"])
    import_stl(QA_DIR / "top_mock.stl", "Top", mats["top"])
    point_camera((-128, -190, 96), (-2, -4, 38), lens=48.0)
    render_view("06_usb_left_reversibility.png")

    # 7. Dual-Mode USB-C: direct straight cable plugged into the +X side port
    clear_scene()
    setup_studio()
    mats = load_mats()
    import_stl(QA_DIR / "pod_world.stl", "Pod", mats["pod"])
    import_stl(QA_DIR / "cover_world.stl", "Cover", mats["cover"])
    import_stl(QA_DIR / "stand_asm.stl", "Stand", mats["stand"])
    import_stl(QA_DIR / "display_world.stl", "Display", mats["display"])
    import_stl(QA_DIR / "usbc_straight_world.stl", "USBC_Straight", mats["usbc"])
    import_stl(QA_DIR / "top_mock.stl", "Top", mats["top"])
    point_camera((190, -145, 78), (22, -6, 38), lens=46.0)
    render_view("07_straight_usbc_cable.png")

    print(f"All 7 QA renders saved to {OUT_DIR}")


if __name__ == "__main__":
    main()
