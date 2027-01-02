"""Keep the editable Blender file in the same metre scale and layout as Village.sparkscene."""

from math import radians
import bpy
from mathutils import Matrix, Vector
from canvas import co

# Geometry is modelled at its final size before export divides out the runtime scale.
for name, x, z, yaw in [
    ("Pip the orchard knight", 0, 0, 180),
    ("Trader", -4.35, 7.035, 155),
    ("Elder Thorn", 2.4, 1.5, 205),
    ("Gate Watch", 3.635, 6.129, 210),
    ("The Cask Warden", 4.6, 3.8, 220),
    ("Cider star", -2.2, 1.6, 0),
    ("Tour fruit stall", -5.22, -4.233, 0),
    ("Tour shrine", -1.92, -9.001, 0),
    ("Tour shelter", 5.812, -4.431, 0),
]:
    collection = bpy.data.collections[name]
    matrix = Matrix.Translation(co(x, 0, z)) @ Matrix.Rotation(radians(yaw), 4, "Z")
    if name == "Tour shelter":
        matrix = matrix @ Matrix.Scale(0.816, 4)
    for ob in collection.objects:
        ob.matrix_world = matrix @ ob.matrix_world
    if name.startswith("Tour "):
        collection.hide_viewport = True
        collection.hide_render = True
bpy.ops.object.select_all(action="DESELECT")
scene = bpy.context.scene
cam = bpy.data.objects.new("Opening view", bpy.data.cameras.new("Ciderwake"))
scene.collection.objects.link(cam)
cam.location = co(0, 5, -9)
cam.rotation_euler[0] = radians(72)
cam.data.sensor_fit = "VERTICAL"
cam.data.angle = radians(55)
cam.data.clip_end = 1000
scene.camera = cam
scene.render.resolution_x = 1280
scene.render.resolution_y = 720
bpy.context.view_layer.objects.active = cam
for screen in bpy.data.screens:
    for area in screen.areas:
        if area.type == "VIEW_3D":
            area.spaces.active.region_3d.view_perspective = "CAMERA"
            area.spaces.active.shading.color_type = "MATERIAL"
            area.spaces.active.overlay.show_overlays = False
