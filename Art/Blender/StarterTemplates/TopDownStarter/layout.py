"""Arrange linked display instances at Spark scale and locate the opening camera."""

import bpy
from math import radians
from mathutils import Matrix
import canvas
from placement import ITEMS, TOUR, LENS
from canvas import co

bpy.context.view_layer.update()


def pose(key, source, x, y, z, yaw, scale, group):
    collection, origin, authored = canvas.sources[key]
    transform = (
        Matrix.Translation(co(x, y, z))
        @ Matrix.Rotation(radians(yaw), 4, "Z")
        @ Matrix.Diagonal((scale[0] / authored[0], scale[2] / authored[2], scale[1] / authored[1], 1.0))
        @ Matrix.Translation(tuple(-q for q in co(*origin)))
    )
    for ob in source:
        item = ob.copy()
        group.objects.link(item)
        item.matrix_world = Matrix.Diagonal((-1.0, 1.0, 1.0, 1.0)) @ transform @ ob.matrix_world


def place(key, x, y, z, yaw, scale, group):
    pose(key, list(canvas.sources[key][0].objects), x, y, z, yaw, scale, group)


groups = {}
for i, name, key, (x, y, z), yaw, scale in ITEMS:
    if key not in groups:
        groups[key] = bpy.data.collections.new("Stock " + key)
        bpy.context.scene.collection.children.link(groups[key])
    place(key, x, y, z, yaw, scale, groups[key])
for name, lens, props in TOUR:
    group = bpy.data.collections.new("Tour " + name)
    bpy.context.scene.collection.children.link(group)
    for label, key, x, y, z, yaw, scale in props:
        place(key, x, y, z, yaw, (scale,) * 3, group)
    group.hide_viewport = True
    group.hide_render = True
for original, origin, authored in canvas.sources.values():
    for ob in list(original.objects):
        bpy.data.objects.remove(ob, do_unlink=True)
    bpy.data.collections.remove(original)
paint = bpy.data.materials.new("Night Shift atlas")
paint.use_nodes = True
nodes = paint.node_tree.nodes
links = paint.node_tree.links
bsdf = nodes.get("Principled BSDF")
bsdf.inputs["Roughness"].default_value = 0.724
for file in ("nightshift", "nightshift_n"):
    image = bpy.data.images.new(file, 1, 1)
    image.source = "FILE"
    image.filepath = "//../../../../Templates/TopDownStarter/Assets/Textures/Switchyard/" + file + ".png"
    tex = nodes.new("ShaderNodeTexImage")
    tex.image = image
    if file == "nightshift":
        tex.location = (-480, 240)
        links.new(tex.outputs["Color"], bsdf.inputs["Base Color"])
    else:
        tex.location = (-600, -100)
        image.colorspace_settings.name = "Non-Color"
        norm = nodes.new("ShaderNodeNormalMap")
        norm.location = (-265, -120)
        links.new(tex.outputs["Color"], norm.inputs["Color"])
        links.new(norm.outputs["Normal"], bsdf.inputs["Normal"])
for ob in groups["court"].objects:
    if ob.data.uv_layers.get("Atlas"):
        ob.data.materials[0] = paint

scene = bpy.context.scene
cam = bpy.data.objects.new("First frame", bpy.data.cameras.new("Switchyard"))
scene.collection.objects.link(cam)
cam.location = co(*LENS[:3])
cam.rotation_euler[0] = radians(90 - LENS[3])
cam.data.sensor_fit = "VERTICAL"
cam.data.angle = radians(LENS[5])
cam.data.clip_end = 1000
scene.camera = cam
scene.render.resolution_x = 1280
scene.render.resolution_y = 720
bpy.ops.object.select_all(action="DESELECT")
bpy.context.view_layer.objects.active = cam
for screen in bpy.data.screens:
    for area in screen.areas:
        if area.type == "VIEW_3D":
            area.spaces.active.region_3d.view_perspective = "CAMERA"
            area.spaces.active.shading.color_type = "MATERIAL"
            area.spaces.active.overlay.show_overlays = False
