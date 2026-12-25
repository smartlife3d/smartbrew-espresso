"""Headless Blender QA render script for the Waveshare 2.0" Landscape Lelit Elizabeth mount."""

from __future__ import annotations

import math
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

    add_area("Key", (-95, -140, 110), (0, 0, 5), 260000, 110, (1.0, 0.98, 0.95))
    add_area("Fill", (120, -90, 60), (0, 0, 5), 110000, 140, (0.88, 0.93, 1.0))
    add_area("Rim", (40, 130, 80), (0, 0, 5), 150000, 100, (1.0, 1.0, 1.0))


def point_camera(loc, target, lens=55.0):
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
    # 1. Mounted Front 3/4 view (USB-LEFT on top of Lelit Elizabeth)
    clear_scene()
    setup_studio()
    mats = load_mats()
    import_stl(QA_DIR / "pod_world.stl", "Pod", mats["pod"])
    import_stl(QA_DIR / "cover_world.stl", "Cover", mats["cover"])
    import_stl(QA_DIR / "stand_asm.stl", "Stand", mats["stand"])
    import_stl(QA_DIR / "display_world.stl", "Display", mats["display"])
    import_stl(QA_DIR / "usbc_world.stl", "USBC", mats["usbc"])
    import_stl(QA_DIR / "top_mock.stl", "Top", mats["top"])
    point_camera((-92, -135, 68), (-2, -4, 24), lens=48.0)
    render_view("01_mounted_front_34.png")

    # 2. Mounted Side Close-up (15° tilt, anti-tip base, high rear USB-C clearance)
    clear_scene()
    setup_studio()
    mats = load_mats()
    import_stl(QA_DIR / "pod_world.stl", "Pod", mats["pod"])
    import_stl(QA_DIR / "cover_world.stl", "Cover", mats["cover"])
    import_stl(QA_DIR / "stand_asm.stl", "Stand", mats["stand"])
    import_stl(QA_DIR / "display_world.stl", "Display", mats["display"])
    import_stl(QA_DIR / "usbc_world.stl", "USBC", mats["usbc"])
    import_stl(QA_DIR / "top_mock.stl", "Top", mats["top"])
    point_camera((-155, -10, 32), (-2, 0, 24), lens=55.0)
    render_view("02_mounted_side_closeup.png")

    # 3. Exploded Assembly (local coords along Y)
    clear_scene()
    setup_studio()
    mats = load_mats()
    import_stl(QA_DIR / "pod_local.stl", "Pod", mats["pod"], offset=(0, -34, 0))
    import_stl(QA_DIR / "display_local.stl", "Display", mats["display"], offset=(0, -10, 0))
    import_stl(QA_DIR / "usbc_local.stl", "USBC", mats["usbc"], offset=(-24, 6, 0))
    import_stl(QA_DIR / "cover_local.stl", "Cover", mats["cover"], offset=(0, 24, 0))
    import_stl(QA_DIR / "stand_asm.stl", "Stand", mats["stand"], offset=(0, 62, -22))
    point_camera((-130, -155, 86), (-6, 12, 10), lens=42.0)
    render_view("03_exploded_assembly.png")

    # 4. Rear Detail (bolted stand, open 36 mm tool channel, unobstructed vents & USB-C exit)
    clear_scene()
    setup_studio()
    mats = load_mats()
    import_stl(QA_DIR / "pod_world.stl", "Pod", mats["pod"])
    import_stl(QA_DIR / "cover_world.stl", "Cover", mats["cover"])
    import_stl(QA_DIR / "stand_asm.stl", "Stand", mats["stand"])
    import_stl(QA_DIR / "display_world.stl", "Display", mats["display"])
    import_stl(QA_DIR / "usbc_world.stl", "USBC", mats["usbc"])
    import_stl(QA_DIR / "top_mock.stl", "Top", mats["top"])
    point_camera((-92, 132, 66), (-2, 2, 24), lens=48.0)
    render_view("04_rear_detail.png")

    # 5. Print Plate (all 3 parts flat on Z = 0, zero supports)
    clear_scene()
    setup_studio()
    mats = load_mats()
    import_stl(HERE / "output" / "slim_front_pod.stl", "Pod", mats["pod"], offset=(-62, 0, 0))
    import_stl(HERE / "output" / "rear_retainer_cover.stl", "Cover", mats["cover"], offset=(20, 0, 0))
    import_stl(HERE / "output" / "top_stand.stl", "Stand", mats["stand"], offset=(90, 0, 0))
    point_camera((14, -180, 145), (14, 0, 10), lens=40.0)
    render_view("05_print_plate.png")

    # 6. USB-RIGHT Reversibility (180°-flipped case bolted onto the exact same stand)
    clear_scene()
    setup_studio()
    mats = load_mats()
    import_stl(QA_DIR / "pod_right_world.stl", "PodR", mats["pod"])
    import_stl(QA_DIR / "cover_right_world.stl", "CoverR", mats["cover"])
    import_stl(QA_DIR / "stand_asm.stl", "Stand", mats["stand"])
    import_stl(QA_DIR / "display_right_world.stl", "DisplayR", mats["display"])
    import_stl(QA_DIR / "usbc_right_world.stl", "USBCR", mats["usbc"])
    import_stl(QA_DIR / "top_mock.stl", "Top", mats["top"])
    point_camera((92, -135, 68), (2, -4, 24), lens=48.0)
    render_view("06_usb_right_reversibility.png")

    print(f"All 6 QA renders saved to {OUT_DIR}")


if __name__ == "__main__":
    main()
