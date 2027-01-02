"""Set out the editable source at runtime scale after individual model export."""

from math import radians
from mathutils import Matrix
import bpy
from canvas import co


def pose(x, y, z, yaw):
    return Matrix.Translation(co(x, y, z)) @ Matrix.Rotation(radians(yaw), 4, "Z")


# Use linked copies for the three alternative tour sets.
bpy.context.view_layer.update()
for source, destination, x, y, z, yaw in [
    ("Tour beacon", "Tour meridian", 8.65, 0, -8.2, 0),
    ("Amber route crystal", "Tour beacon", -7.1, -0.15, -0.5, 0),
    ("Trail guide", "Tour shelter", 6.517, 0, 1.056, 210),
]:
    for ob in list(bpy.data.collections[source].objects):
        item = ob.copy()
        bpy.data.collections[destination].objects.link(item)
        item["tour_copy"] = True
        item.matrix_world = pose(x, y, z, yaw) @ ob.matrix_world

for collection, x, y, z, yaw in [
    ("Iona of the Kestrel survey", 0, 0, -2, 0),
    ("Amber route crystal", 0, 0, 2.2, 0),
    ("The meridian iris", 0, 0, 11, 0),
    ("West arcade", -7.8, 0, 9.5, -24),
    ("East gallery", 7.8, 0, 10, 28),
    ("Trail guide", -4.8, 0, 3.5, 145),
    ("Summit lookout", 4.8, 0, 6, 215),
    ("Tour beacon", -7.1, 0, -0.5, 0),
    ("Tour meridian", 8.65, 0.736, -8.2, 18),
    ("Tour shelter", 8, 0, 2.5, -18),
]:
    group = bpy.data.collections[collection]
    for ob in group.objects:
        if not ob.get("tour_copy"):
            ob.matrix_world = pose(x, y, z, yaw) @ ob.matrix_world
    if collection.startswith("Tour "):
        group.hide_viewport = True
        group.hide_render = True
signs = bpy.data.collections["Trail markers"]
for ob in list(signs.objects):
    for index, (x, z, yaw, s) in enumerate([(-3.2, 5, -18, 1.15), (3.2, 7, 24, 1.25), (1.8, 7.6, 12, 0.85)]):
        marker = ob.copy()
        signs.objects.link(marker)
        marker.matrix_world = (
            Matrix.Translation(co(x, 0.1 * s, z))
            @ Matrix.Rotation(radians(yaw), 4, "Z")
            @ Matrix.Scale(s, 4)
            @ ob.matrix_world
        )
    bpy.data.objects.remove(ob, do_unlink=True)
# The OBJ exporter converts Blender -X into Spark +X. Turn the display copy around
# that axis as well, so the master puts the western flag on the viewer's left.
for ob in bpy.data.objects:
    if ob.type == "MESH":
        ob.matrix_world = Matrix.Diagonal((-1.0, 1.0, 1.0, 1.0)) @ ob.matrix_world
paint = bpy.data.materials.new("Meridian atlas")
paint.use_nodes = True
nodes = paint.node_tree.nodes
links = paint.node_tree.links
bsdf = nodes.get("Principled BSDF")
bsdf.inputs["Roughness"].default_value = 0.818
for file in ("meridian", "meridian_n"):
    image = bpy.data.images.new(file, 1, 1)
    image.source = "FILE"
    image.filepath = "//../../../../Templates/ThirdPersonStarter/Assets/Textures/Mistral/" + file + ".png"
    tex = nodes.new("ShaderNodeTexImage")
    tex.image = image
    if file == "meridian":
        tex.location = (-480, 240)
        links.new(tex.outputs["Color"], bsdf.inputs["Base Color"])
    else:
        tex.location = (-600, -100)
        image.colorspace_settings.name = "Non-Color"
        norm = nodes.new("ShaderNodeNormalMap")
        norm.location = (-265, -120)
        links.new(tex.outputs["Color"], norm.inputs["Color"])
        links.new(norm.outputs["Normal"], bsdf.inputs["Normal"])
for name in ("Summit", "Sky"):
    bpy.data.objects[name].data.materials[0] = paint

scene = bpy.context.scene
cam = bpy.data.objects.new("First frame", bpy.data.cameras.new("Mistral"))
scene.collection.objects.link(cam)
cam.location = co(0, 4.44, -8.4)
cam.rotation_euler[0] = radians(71.10969458785617)
cam.data.sensor_fit = "VERTICAL"
cam.data.angle = radians(58)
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
