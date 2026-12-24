import json
import sys

import bpy
import numpy


def collect_objects(layer_collection, out):
	# exporter writes unevaluated objects at the damn origin
	for child in layer_collection.children:
		if child.exclude or child.collection.hide_viewport or child.collection.hide_render:
			continue
		child.hide_viewport = False
		out.update(child.collection.objects)
		collect_objects(child, out)


def has_ngons(mesh):
	counts = numpy.empty(len(mesh.polygons), dtype=numpy.int32)
	mesh.polygons.foreach_get("loop_total", counts)
	return counts.size > 0 and int(counts.max()) > 4


def main():
	output = sys.argv[sys.argv.index("--") + 1]
	if not bpy.data.filepath:
		print("Error: .blend file didn't load")
		sys.exit(1)

	view_layer = bpy.context.view_layer
	candidates = set(view_layer.layer_collection.collection.objects)
	collect_objects(view_layer.layer_collection, candidates)
	chosen = [obj for obj in candidates if not obj.hide_viewport and not obj.hide_render]

	for obj in view_layer.objects:
		obj.select_set(False)
	for obj in chosen:
		obj.hide_set(False)
		obj.select_set(True)

	for obj in chosen:
		if obj.type != "MESH":
			continue
		keys = obj.data.shape_keys
		keyed = keys is not None and len(keys.key_blocks) > 1
		if keyed and any(modifier.show_viewport and modifier.type != "ARMATURE" for modifier in obj.modifiers):
			print("Warning: {}: shape keys dropped (non-Armature modifiers applied)".format(obj.name))
		elif not keyed and has_ngons(obj.data):
			# Blender computes no tangents for n-gons
			triangulate = obj.modifiers.new("Triangulate", "TRIANGULATE")
			triangulate.min_vertices = 5
			if hasattr(triangulate, "keep_custom_normals"):
				triangulate.keep_custom_normals = True

	units = bpy.context.scene.unit_settings
	options = {
		"filepath": output,
		"check_existing": False,
		"export_format": "GLB",
		"use_selection": True,
		"use_active_scene": True,
		"export_apply": True,
		"export_yup": True,
		"export_tangents": True,
		"export_try_sparse_sk": False,
		"export_cameras": False,
		"export_lights": False,
		"export_extras": False,
		"export_image_format": "AUTO",
		"will_save_settings": False,
	}
	known = set(bpy.ops.export_scene.gltf.get_rna_type().properties.keys())
	result = bpy.ops.export_scene.gltf(**{name: value for name, value in options.items() if name in known})
	if "FINISHED" not in result:
		print("Error: glTF export didn't finish")
		sys.exit(1)

	report = {"unitScale": 1.0 if units.system == "NONE" else units.scale_length}
	print("SLT_BLEND_REPORT " + json.dumps(report))


main()
