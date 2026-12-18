import sys

import bpy

output = sys.argv[sys.argv.index("--") + 1]

for obj in list(bpy.data.objects):
	bpy.data.objects.remove(obj, do_unlink=True)


def cube(name, location, size=0.5):
	bpy.ops.mesh.primitive_cube_add(size=size, location=location)
	obj = bpy.context.active_object
	obj.name = name
	return obj


image = bpy.data.images.new("Checker", width=8, height=8)
pixels = []
for y in range(8):
	for x in range(8):
		pixels += [1.0, 0.2, 0.2, 1.0] if (x + y) % 2 == 0 else [0.2, 0.2, 1.0, 1.0]
image.pixels = pixels
image.pack()

material = bpy.data.materials.new("Painted")
material.use_nodes = True
shader = material.node_tree.nodes.get("Principled BSDF")
texture = material.node_tree.nodes.new("ShaderNodeTexImage")
texture.image = image
material.node_tree.links.new(texture.outputs["Color"], shader.inputs["Base Color"])
shader.inputs["Roughness"].default_value = 0.25
shader.inputs["Metallic"].default_value = 0.5

crate = cube("Crate", (0.0, 0.0, 1.0), 2.0)
crate.data.materials.append(material)
bevel = crate.modifiers.new("Bevel", "BEVEL")
bevel.width = 0.1
bevel.segments = 2

socket = bpy.data.objects.new("Socket", None)
bpy.context.scene.collection.objects.link(socket)
socket.parent = crate
socket.location = (0.0, 0.0, 1.5)

bpy.ops.object.armature_add(location=(4.0, 0.0, 0.0))
rig = bpy.context.active_object
rig.name = "Rig"
bpy.ops.object.mode_set(mode="EDIT")
root = rig.data.edit_bones[0]
root.name = "Root"
root.head = (0.0, 0.0, 0.0)
root.tail = (0.0, 0.0, 1.0)
tip = rig.data.edit_bones.new("Tip")
tip.head = (0.0, 0.0, 1.0)
tip.tail = (0.0, 0.0, 2.0)
tip.parent = root
bpy.ops.object.mode_set(mode="OBJECT")

bpy.ops.mesh.primitive_cylinder_add(vertices=8, radius=0.2, depth=2.0, location=(4.0, 0.0, 1.0))
arm = bpy.context.active_object
arm.name = "Arm"
lower = arm.vertex_groups.new(name="Root")
upper = arm.vertex_groups.new(name="Tip")
for vertex in arm.data.vertices:
	(lower if (arm.matrix_world @ vertex.co).z < 1.0 else upper).add([vertex.index], 1.0, "REPLACE")
arm.parent = rig
arm.modifiers.new("Armature", "ARMATURE").object = rig

action = bpy.data.actions.new("Wave")
rig.animation_data_create()
rig.animation_data.action = action
bone = rig.pose.bones["Tip"]
bone.rotation_mode = "XYZ"
bone.rotation_euler = (0.0, 0.0, 0.0)
bone.keyframe_insert("rotation_euler", frame=1)
bone.rotation_euler = (0.8, 0.0, 0.0)
bone.keyframe_insert("rotation_euler", frame=25)

bpy.ops.mesh.primitive_grid_add(x_subdivisions=8, y_subdivisions=8, size=1.0, location=(-4.0, 0.0, 0.0))
face = bpy.context.active_object
face.name = "Face"
face.shape_key_add(name="Basis")
face.shape_key_add(name="Smile").data[0].co.z += 0.25

bpy.ops.mesh.primitive_plane_add(size=1.0, location=(-6.0, 0.0, 0.0))
mirrored = bpy.context.active_object
mirrored.name = "MirroredFace"
mirrored.shape_key_add(name="Basis")
for point in mirrored.shape_key_add(name="Frown").data:
	point.co.z -= 0.25
mirrored.modifiers.new("Mirror", "MIRROR")

cube("EyeHidden", (0.0, 4.0, 0.0)).hide_set(True)
cube("ViewportDisabled", (1.0, 4.0, 0.0)).hide_viewport = True
render_disabled = cube("RenderDisabled", (3.0, 0.0, 3.0))
render_disabled.hide_render = True
child = cube("ChildOfRenderDisabled", (3.0, 0.0, 4.0), 0.25)
child.parent = render_disabled
child.matrix_parent_inverse = render_disabled.matrix_world.inverted()

excluded = bpy.data.collections.new("Excluded")
bpy.context.scene.collection.children.link(excluded)
inside = cube("InExcluded", (2.0, 4.0, 0.0))
for collection in list(inside.users_collection):
	collection.objects.unlink(inside)
excluded.objects.link(inside)
bpy.context.view_layer.layer_collection.children["Excluded"].exclude = True

bpy.ops.object.camera_add(location=(0.0, -10.0, 3.0))
bpy.ops.object.light_add(type="POINT", location=(2.0, -2.0, 4.0))

other = bpy.data.scenes.new("Other")
stray = bpy.data.objects.new("OtherSceneEmpty", None)
other.collection.objects.link(stray)

bpy.context.scene.unit_settings.system = "METRIC"
bpy.context.scene.unit_settings.scale_length = 0.5

bpy.ops.wm.save_as_mainfile(filepath=output)
