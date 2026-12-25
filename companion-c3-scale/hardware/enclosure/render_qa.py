"""Headless Blender QA renderer for the Companion C3 Scale enclosure."""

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

    # Bright neutral studio background
    world = bpy.data.worlds.new("StudioWorld")
    scene.world = world
    world.use_nodes = True
    bg = world.node_tree.nodes.get("Background")
    if bg:
        bg.inputs["Color"].default_value = (0.88, 0.90, 0.92, 1.0)
        bg.inputs["Strength"].default_value = 0.7

    # Key, fill, and rim area lights
    def add_light(name, ltype, energy, loc, rot_deg, size=250.0):
        ldata = bpy.data.lights.new(name=name, type=ltype)
        ldata.energy = energy
        if hasattr(ldata, "size"):
            ldata.size = size
        lobj = bpy.data.objects.new(name, ldata)
        bpy.context.collection.objects.link(lobj)
        lobj.location = loc
        lobj.rotation_euler = tuple(math.radians(a) for a in rot_deg)

    add_light("KeyLight", "AREA", 180000.0, (-180.0, -220.0, 260.0), (45.0, 0.0, -38.0), size=280.0)
    add_light("FillLight", "AREA", 90000.0, (240.0, -160.0, 180.0), (55.0, 0.0, 52.0), size=320.0)
    add_light("RimLight", "AREA", 70000.0, (0.0, 260.0, 220.0), (-50.0, 0.0, 180.0), size=300.0)


def point_camera(loc: tuple[float, float, float], target: tuple[float, float, float], lens: float = 48.0) -> None:
    cam_data = bpy.data.cameras.new("QACam")
    cam_data.lens = lens
    cam_data.clip_start = 1.0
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
        "chassis": make_mat("Chassis", (0.16, 0.18, 0.21, 1.0), roughness=0.45),
        "bezel": make_mat("Bezel", (0.23, 0.26, 0.30, 1.0), roughness=0.40),
        "pan": make_mat("Pan", (0.30, 0.34, 0.38, 1.0), roughness=0.35),
        "retainers": make_mat("Retainers", (0.85, 0.45, 0.12, 1.0), roughness=0.45),
        "alu": make_mat("Aluminum", (0.76, 0.78, 0.80, 1.0), roughness=0.28, metallic=0.85),
        "pcb_blue": make_mat("PCBBlue", (0.08, 0.26, 0.58, 1.0), roughness=0.45),
        "pcb_green": make_mat("PCBGreen", (0.09, 0.42, 0.18, 1.0), roughness=0.45),
        "pcb_red": make_mat("PCBRed", (0.65, 0.10, 0.10, 1.0), roughness=0.45),
        "pcb_black": make_mat("PCBBlack", (0.10, 0.10, 0.12, 1.0), roughness=0.45),
        "oled_glass": make_mat("OLEDGlass", (0.05, 0.10, 0.16, 1.0), roughness=0.15),
    }


def load_assembly(mats, z_offsets=None):
    z_offsets = z_offsets or {}
    objs = {}
    objs["base"] = import_stl(OUT_DIR / "base_chassis.stl", "BaseChassis", mats["chassis"], loc=(0, 0, z_offsets.get("base", 0.0)))
    objs["bezel"] = import_stl(QA_DIR / "front_bezel_asm.stl", "FrontBezel", mats["bezel"], loc=(0, 0, z_offsets.get("bezel", 0.0)))
    objs["pan"] = import_stl(QA_DIR / "weighing_pan_asm.stl", "WeighingPan", mats["pan"], loc=(0, 0, z_offsets.get("pan", 0.0)))

    sw_ret_p = QA_DIR / "switch_retainer_asm.stl"
    if sw_ret_p.exists():
        objs["sw_ret"] = import_stl(sw_ret_p, "SwitchRetainerAsm", mats["retainers"], loc=(0, 0, z_offsets.get("sw_ret", 0.0)))

    hw_specs = [
        ("LoadCell_1kg_YZC131", "alu"),
        ("Battery_18650_Module", "pcb_blue"),
        ("ESP32_C3_SuperMini", "pcb_black"),
        ("HX711_ADC", "pcb_green"),
        ("PowerSwitch_SUNGMUN21", "pcb_red"),
        ("OLED_091_SSD1306", "oled_glass"),
        ("Touch_HW763", "pcb_red"),
    ]
    for name, mat_key in hw_specs:
        p = QA_DIR / f"{name}.stl"
        if p.exists():
            objs[name] = import_stl(p, name, mats[mat_key], loc=(0, 0, z_offsets.get(name, 0.0)))
    return objs


def render_assembled_views() -> None:
    clear_scene()
    setup_world_and_lights()
    mats = build_materials()
    load_assembly(mats)

    # 01: Front-Left 3/4 view (OLED, Touch ring, Battery & C3 USB-C cutouts, floating pan gap)
    point_camera((-165.0, -135.0, 115.0), (-4.0, 48.0, 18.0), lens=48.0)
    render_to("01_assembled_front_left.png")

    # 02: Front-Right 3/4 view (Power switch recess, floating pan drip skirt)
    point_camera((165.0, -125.0, 105.0), (4.0, 46.0, 18.0), lens=48.0)
    render_to("02_assembled_front_right.png")


def render_exploded_view() -> None:
    clear_scene()
    setup_world_and_lights()
    mats = build_materials()
    z_off = {
        "base": 0.0,
        "ESP32_C3_SuperMini": 24.0,
        "HX711_ADC": 24.0,
        "PowerSwitch_SUNGMUN21": 24.0,
        "Battery_18650_Module": 32.0,
        "LoadCell_1kg_YZC131": 45.0,
        "OLED_091_SSD1306": 44.0,
        "Touch_HW763": 44.0,
        "bezel": 66.0,
        "pan": 74.0,
    }
    load_assembly(mats, z_offsets=z_off)
    import_stl(OUT_DIR / "retainers_and_spacers.stl", "Retainers", mats["retainers"], loc=(95.0, 45.0, 0.0))

    point_camera((-195.0, -195.0, 185.0), (15.0, 50.0, 44.0), lens=44.0)
    render_to("03_exploded.png")


def render_interior_view() -> None:
    clear_scene()
    setup_world_and_lights()
    mats = build_materials()
    objs = load_assembly(mats)
    # Hide pan and bezel to look straight into populated base_chassis
    objs["pan"].hide_render = True
    objs["bezel"].hide_render = True

    point_camera((-55.0, -110.0, 175.0), (0.0, 52.0, 10.0), lens=50.0)
    render_to("04_chassis_interior.png")


def render_underside_parts() -> None:
    clear_scene()
    setup_world_and_lights()
    mats = build_materials()
    # Base flipped upside down on the left (base is 102x106, centered at X=-120, Y=0)
    import_stl(OUT_DIR / "base_chassis.stl", "BaseBottom", mats["chassis"], loc=(-120.0, 53.0, 24.0), rot=(180.0, 0.0, 0.0))
    # Print-oriented bezel & pan are ALREADY top-face-down & centered around (0,0)
    import_stl(OUT_DIR / "front_bezel.stl", "BezelUnderside", mats["bezel"], loc=(0.0, -55.0, 0.0))
    import_stl(OUT_DIR / "weighing_pan.stl", "PanUnderside", mats["pan"], loc=(0.0, 10.0, 0.0))
    import_stl(OUT_DIR / "retainers_and_spacers.stl", "RetainersPlate", mats["retainers"], loc=(95.0, -10.0, 0.0))

    point_camera((-10.0, -210.0, 255.0), (-10.0, -5.0, 10.0), lens=42.0)
    render_to("05_underside_parts.png")


def render_cross_section() -> None:
    clear_scene()
    setup_world_and_lights()
    mats = build_materials()
    objs = load_assembly(mats)

    # Boolean slice box removing everything with X < -20.0 (cuts right through M4 load-cell pedestal,
    # load-cell center/beam, 18650 battery cell, and OLED pocket)
    bpy.ops.mesh.primitive_cube_add(size=1.0, location=(-70.0, 55.0, 20.0))
    cutter = bpy.context.active_object
    cutter.name = "SectionCutter"
    cutter.scale = (100.0, 180.0, 100.0)
    cutter.hide_render = True

    for name, obj in objs.items():
        mod = obj.modifiers.new(name="Slice", type="BOOLEAN")
        mod.operation = "DIFFERENCE"
        mod.solver = "EXACT"
        mod.object = cutter

    point_camera((-155.0, 50.0, 32.0), (15.0, 52.0, 18.0), lens=55.0)
    render_to("06_cross_section.png")


def main() -> None:
    render_assembled_views()
    render_exploded_view()
    render_interior_view()
    render_underside_parts()
    render_cross_section()
    print(f"Rendered 6 QA views to {RENDER_DIR}")


if __name__ == "__main__":
    main()
