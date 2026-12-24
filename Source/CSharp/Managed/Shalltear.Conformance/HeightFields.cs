using System;

using Shalltear.Interop;

namespace Shalltear.Conformance;

static partial class PhysicsTests {
	static readonly Vec3 FIELD_PLACE = new(0f, 0f, 1600f);

	static ushort[] Flat(int samples, ushort value) {
		ushort[] heights = new ushort[samples * samples];
		Array.Fill(heights, value);
		return heights;
	}

	static bool HitsDown(Vec3 from, out RaycastHit hit) {
		return Physics.Raycast(new Ray(from, new Vec3(0f, -1f, 0f)), out hit, 20f);
	}

	static PhysicsMaterial StagedSurface() {
		PhysicsMaterial? surface = ObjectCache.Find<PhysicsMaterial>(BindingProbe.FindAsset("project://Assets/Surface.physmat"));
		if (Gone(surface)) {
			throw new ConformanceFailure("no PhysicsMaterial at Assets/Surface.physmat");
		}
		return surface!;
	}

	[ConformanceTest]
	internal static void HeightFieldTakesFieldsAndHoles() {
		SceneObject ground = Place("HeightField", FIELD_PLACE);
		HeightFieldCollider field = ground.AddComponent<HeightFieldCollider>();
		Check.Same(field, ground.GetComponent<HeightFieldCollider>());
		Check.Same<Collider>(field, ground.GetComponent<Collider>());
		Check.True(field.FieldCount == 0 && !field.IsInSimulation && field.CellMaterials.Length == 0, "no field yet");

		HeightFieldLayout layout = new() { position = new Vec3(-4f, 0f, -4f), samplesX = 9, samplesZ = 9, spacing = 1f, heightStep = 1f / 128f };
		byte[] cells = new byte[64];
		cells[4 * 8 + 4] = HeightFieldCollider.HEIGHT_FIELD_OPEN_CELL;
		uint id = field.AddField(layout, Flat(9, 128), cells);
		Check.True(id != 0 && field.HasField(id) && !field.HasField(id + 1) && field.FieldCount == 1, "field added");
		Check.True(field.GetFieldLayout(id, out HeightFieldLayout kept), "layout read");
		Check.True(kept.samplesX == 9 && kept.samplesZ == 9 && kept.spacing == 1f && kept.position.x == -4f && kept.heightStep == 1f / 128f, "layout kept");
		Check.True(field.GetFieldHeight(id, 4, 4, out float height), "height read");
		Near(1f, height, 1e-4f, "sample height");
		Check.True(!field.GetFieldHeight(id, 9, 0, out _), "no sample past the row");
		Check.Equal(0u, field.AddField(layout, Flat(3, 128), default));
		Step(1);
		Check.True(field.IsInSimulation, "in the simulation once built");

		Check.True(HitsDown(FIELD_PLACE + new Vec3(-2.5f, 10f, -2.5f), out RaycastHit hit), "ray hits the field");
		Check.Same<Collider>(field, hit.Collider);
		Check.Same(ground, hit.Object);
		Near(1f, hit.point.y, 1e-3f, "hit height");
		Check.True(!HitsDown(FIELD_PLACE + new Vec3(0.5f, 10f, 0.5f), out _), "open cell lets the ray through");

		layout.heightBase = 1f;
		Check.True(field.ReplaceField(id, layout, Flat(9, 128), default), "field replaced");
		Step(1);
		Check.True(field.GetFieldHeight(id, 4, 4, out height), "replaced height read");
		Near(2f, height, 1e-4f, "replaced height");
		Check.True(HitsDown(FIELD_PLACE + new Vec3(0.5f, 10f, 0.5f), out hit), "replacement has no hole");
		Near(2f, hit.point.y, 1e-3f, "replaced hit height");

		PhysicsMaterial surface = StagedSurface();
		field.CellMaterials = new[] { surface };
		Check.Equal(1, field.CellMaterials.Length);
		Check.Same(surface, field.CellMaterials[0]);
		field.CellMaterials = Array.Empty<PhysicsMaterial>();

		Check.True(field.RemoveField(id) && !field.RemoveField(id) && field.FieldCount == 0, "field removed once");
		field.AddField(layout, Flat(9, 128), default);
		field.AddField(layout, Flat(9, 128), default);
		Check.Equal(2u, field.FieldCount);
		field.ClearFields();
		Check.Equal(0u, field.FieldCount);
		Retire(ground);
	}

	[ConformanceTest]
	internal static void TerrainColliderFollowsAViewer() {
		Terrain terrain = TerrainTests.Ground(out SceneObject owner);
		Vec3 spot = TerrainTests.PLACE + new Vec3(300.5f, 0f, 400.25f);
		SceneObject eye = Place("TerrainEye", spot);
		eye.AddComponent<TerrainViewer>().Pages = false;
		TerrainCollider collider = owner.AddComponent<TerrainCollider>();
		Check.Same<HeightFieldCollider>(collider, owner.GetComponent<HeightFieldCollider>());
		Check.True(collider.Mode == TerrainCollisionMode.AroundViewers && collider.TreeColliders && collider.LayerMaterials.Length == 0, "defaults");
		Check.Equal(256f, collider.CollisionDistance);
		Check.Equal(256f, terrain.CollisionDistance);
		collider.CollisionDistance = 1f;
		Check.Equal(16f, collider.CollisionDistance);
		collider.CollisionDistance = 100000f;
		Check.Equal(4096f, collider.CollisionDistance);
		collider.CollisionDistance = 16f;
		collider.TreeColliders = false;
		Check.True(!collider.TreeColliders, "tree colliders off");
		collider.SetEnabled(false);
		Check.Equal(0f, terrain.CollisionDistance);
		collider.SetEnabled(true);
		Check.Equal(16f, terrain.CollisionDistance);

		Step(1);
		Check.Equal(1u, terrain.CollisionPageCount);
		Check.True(terrain.GetCollisionPage(0, out TerrainPageCoord page) && page.x == 1 && page.z == 1, "page under the viewer");
		Check.True(!terrain.GetCollisionPage(1, out _), "nothing past the count");
		Check.True(collider.FieldCount == 1 && terrain.IsPageLoaded(1, 1), "1 field");
		Check.True(collider.IsLoadedAt(spot) && !collider.IsLoadedAt(TerrainTests.PLACE + new Vec3(100f, 0f, 100f)), "field under the viewer only");
		Check.True(terrain.SampleHeight(spot, out float height), "height read");
		Check.True(Physics.Raycast(new Ray(new Vec3(spot.x, height + 50f, spot.z), new Vec3(0f, -1f, 0f)), out RaycastHit hit), "ray hits the field");
		Check.Same<Collider>(collider, hit.Collider);
		Near(height, hit.point.y, 0.01f, "field height");

		PhysicsMaterial surface = StagedSurface();
		collider.LayerMaterials = new[] { surface };
		Check.Same(surface, collider.LayerMaterials[0]);
		Check.Same(surface, collider.CellMaterials[0]);
		collider.LayerMaterials = Array.Empty<PhysicsMaterial>();
		collider.RefreshPages(new[] { page });
		collider.RefreshAll();
		Step(1);
		Check.Equal(1u, collider.FieldCount);

		collider.Mode = TerrainCollisionMode.Everything;
		Step(1);
		TerrainAsset asset = terrain.Asset!;
		Check.Equal(0f, terrain.CollisionDistance);
		Check.Equal(asset.TileCount * asset.TilePages * asset.TilePages, collider.FieldCount);
		Retire(eye, owner);
	}
	[ConformanceTest]
	internal static void HeightFieldPlacesPrototypeShapes() {
		Vec3 place = FIELD_PLACE + new Vec3(40f, 0f, 0f);
		SceneObject ground = Place("PrototypeField", place);
		HeightFieldCollider field = ground.AddComponent<HeightFieldCollider>();
		HeightFieldLayout layout = new() { position = new Vec3(-4f, 0f, -4f), samplesX = 9, samplesZ = 9, spacing = 1f, heightStep = 1f / 128f };
		Check.True(field.AddField(layout, Flat(9, 0), default) != 0, "field added");
		SceneObject post = Place("PrototypePost", new Vec3(0f, -900f, 0f));
		post.AddComponent<BoxCollider>().Center = new Vec3(0f, 0.5f, 0f);
		SceneObject bare = Place("PrototypeBare", new Vec3(0f, -900f, 0f));
		Check.Equal(0u, field.AddPrototypeShapes(bare, new Vec3(0f, 0f, 0f), Quat.Identity, new Vec3(1f, 1f, 1f)));
		uint shapes = field.AddPrototypeShapes(post, new Vec3(2f, 0f, 2f), Quat.Identity, new Vec3(1f, 3f, 1f));
		Check.True(shapes != 0 && field.PrototypeShapesCount == 1 && field.FieldCount == 1 && !field.HasField(shapes), "prototype placed");
		Step(1);
		Check.True(HitsDown(place + new Vec3(2f, 10f, 2f), out RaycastHit hit), "ray hits the placement");
		Check.Same<Collider>(field, hit.Collider);
		Near(3f, hit.point.y, 1e-3f, "placement's top");
		Check.True(field.RemovePrototypeShapes(shapes) && !field.RemovePrototypeShapes(shapes) && field.PrototypeShapesCount == 0, "removed once");
		Step(1);
		Check.True(HitsDown(place + new Vec3(2f, 10f, 2f), out hit), "ray hits the field");
		Near(0f, hit.point.y, 1e-3f, "field under the placement");
		Retire(post, bare, ground);
	}

	[ConformanceTest]
	internal static void TerrainColliderGivesTreesColliders() {
		Terrain terrain = TerrainTests.Ground(out SceneObject owner);
		Vec3 grove = TerrainTests.PLACE + TerrainTests.GROVE;
		SceneObject eye = Place("TreeColliderEye", grove);
		eye.AddComponent<TerrainViewer>();
		TerrainCollider collider = owner.AddComponent<TerrainCollider>();
		collider.CollisionDistance = 64f;
		Step(1);
		Check.Equal(3u, collider.TreeColliderCount);
		Check.Equal(3u, collider.PrototypeShapesCount);
		TerrainTree[] found = terrain.FindTrees(grove, 50f);
		Check.Equal(3, found.Length);
		Check.True(terrain.SampleHeight(found[0].position, out float ground), "ground under a tree");
		Check.True(HitsDown(found[0].position + new Vec3(0f, 10f, 0f), out RaycastHit hit), "ray hits the tree");
		Check.Same<Collider>(collider, hit.Collider);
		Near(ground + 0.5f, hit.point.y, 0.01f, "top of the tree's box");
		Check.True(terrain.SetTreeHidden(found[0].id, true), "hidden");
		Step(1);
		Check.Equal(2u, collider.TreeColliderCount);
		Check.True(terrain.SetTreeHidden(found[0].id, false), "shown");
		collider.TreeColliders = false;
		Step(1);
		Check.Equal(0u, collider.TreeColliderCount);
		Retire(eye, owner);
	}
}
