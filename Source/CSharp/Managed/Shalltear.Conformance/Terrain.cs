using System;

using Shalltear.Interop;

namespace Shalltear.Conformance;

static class TerrainTests {
	const string GROUND = "project://Assets/Ground.slterrain";
	internal static readonly Vec3 PLACE = new(20000f, 0f, 20000f);
	internal static readonly Vec3 GROVE = new(605f, 0f, 610f);

	static bool Gone(EngineObject? value) {
		return value == null;
	}

	static void Near(float expected, float actual, float tolerance, string what) {
		Check.True(MathF.Abs(expected - actual) <= tolerance, what + ": expected " + expected + ", got " + actual);
	}

	internal static Terrain Ground(out SceneObject owner) {
		owner = SceneSystem.CreateObject("Ground");
		owner.WorldPosition = PLACE;
		Terrain terrain = owner.AddComponent<Terrain>();
		terrain.Asset = AnimationTests.Stored<TerrainAsset>(GROUND);
		return terrain;
	}

	static void Retire(SceneObject used) {
		used.SetActive(false);
		used.Destroy();
	}

	[ConformanceTest]
	internal static void SettingsRoundTrip() {
		SceneObject owner = SceneSystem.CreateObject("Unloaded");
		owner.WorldPosition = PLACE;
		Terrain terrain = owner.AddComponent<Terrain>();
		Check.Same(terrain, owner.GetComponent<Terrain>());
		Check.True(Gone(terrain.Asset) && Gone(terrain.Material), "no asset, no material");
		Check.True(terrain.Draw && terrain.LoadOnStart, "defaults on");
		Check.Equal(2f, terrain.PixelError);
		Check.Equal(256f, terrain.FullResolutionDistance);
		Check.Equal(384f, terrain.LayerDistance);
		Check.Equal(0f, terrain.HeightTransition);
		Check.Equal(ShadowCasting.On, terrain.CastShadows);

		terrain.Draw = false;
		terrain.LoadOnStart = false;
		terrain.PixelError = 4f;
		terrain.FullResolutionDistance = 512f;
		terrain.LayerDistance = 100f;
		terrain.HeightTransition = 0.25f;
		terrain.CastShadows = ShadowCasting.Off;
		Check.True(!terrain.Draw && !terrain.LoadOnStart, "switches");
		Check.Equal(4f, terrain.PixelError);
		Check.Equal(512f, terrain.FullResolutionDistance);
		Check.Equal(100f, terrain.LayerDistance);
		Check.Equal(0.25f, terrain.HeightTransition);
		Check.Equal(ShadowCasting.Off, terrain.CastShadows);

		terrain.PixelError = 64f;
		terrain.FullResolutionDistance = 1f;
		terrain.LayerDistance = -5f;
		terrain.HeightTransition = 2f;
		Check.Equal(32f, terrain.PixelError);
		Check.Equal(16f, terrain.FullResolutionDistance);
		Check.Equal(0f, terrain.LayerDistance);
		Check.Equal(1f, terrain.HeightTransition);

		Material glow = AnimationTests.Stored<Material>("project://Assets/Glow.mat");
		terrain.Material = glow;
		Check.Same(glow, terrain.Material);
		terrain.Material = null;
		Check.True(Gone(terrain.Material), "material cleared");

		Check.True(!terrain.Sample(PLACE, out TerrainSample sample) && !terrain.SampleHeight(PLACE, out float height), "nothing to sample");
		Check.True(Gone(terrain.SampleLayer(PLACE)) && !terrain.Raycast(new Ray(PLACE, new Vec3(0f, -1f, 0f)), 100f, out TerrainHit hit), "nothing to hit");
		Check.True(!terrain.IsRegionLoaded(PLACE, 10f) && !terrain.LoadRegion(PLACE, 10f, 0.5f), "nothing to load");
		Check.Equal(0u, terrain.ResidentPageCount);
		Check.Equal(0u, terrain.WantedPageCount);
		AABB bounds = terrain.WorldBounds;
		Check.True(bounds.min.x > bounds.max.x, "bounds invalid before pages load");
		Retire(owner);
	}

	[ConformanceTest]
	internal static void ReadsAHeightAndCastsARay() {
		Terrain terrain = Ground(out SceneObject owner);
		Vec3 center = PLACE + new Vec3(300.5f, 0f, 400.25f);
		Check.True(terrain.LoadRegion(center, 20f), "region loaded");
		Check.True(terrain.IsRegionLoaded(center, 20f), "region reported loaded");
		Check.True(terrain.SampleHeight(center, out float height), "height read");
		Check.True(terrain.Sample(center, out TerrainSample sample), "sample read");
		Check.Equal(0, (int)sample.level);
		Check.True(!sample.hole && sample.normal.y > 0f, "ground faces up");
		Near(height, sample.height, 1e-4f, "sample height");

		Vec3 above = center + new Vec3(0f, 500f, 0f);
		Check.True(terrain.Raycast(new Ray(above, new Vec3(0f, -1f, 0f)), 1000f, out TerrainHit hit), "ray hit");
		Near(height, hit.point.y, 0.01f, "hit height");
		Near(above.y - height, hit.distance, 0.01f, "hit distance");
		Near(sample.normal.y, hit.normal.y, 1e-4f, "hit normal");
		Check.True(!terrain.Raycast(new Ray(above, new Vec3(0f, 1f, 0f)), 1000f, out hit), "ray away misses");
		Check.True(!terrain.Raycast(new Ray(above, new Vec3(0f, -1f, 0f)), 10f, out hit), "short ray misses");

		TerrainAsset asset = terrain.Asset!;
		Check.True(Gone(terrain.SampleLayer(center)), "no layer before the asset has one");
		ulong layerId = BindingProbe.MakeAsset("TerrainLayer");
		TerrainLayer layer = ObjectCache.Find<TerrainLayer>(layerId)!;
		asset.Layers = new[] { layer };
		Check.Same(layer, terrain.SampleLayer(center));
		asset.Layers = Array.Empty<TerrainLayer>();
		BindingProbe.FreeAsset(layerId);
		Retire(owner);
	}

	[ConformanceTest]
	internal static void FindsEnabledTerrains() {
		uint before = Terrain.EnabledCount;
		Terrain terrain = Ground(out SceneObject owner);
		Check.Equal(before + 1, Terrain.EnabledCount);
		Vec3 inside = PLACE + new Vec3(100f, 0f, 100f);
		Check.True(terrain.LoadRegion(inside, 1f), "region loaded");
		Check.Same(terrain, Terrain.FindAt(inside));
		Check.True(Gone(Terrain.FindAt(PLACE + new Vec3(-5000f, 0f, 0f))), "nothing far outside");
		bool listed = false;
		for (uint index = 0; index < Terrain.EnabledCount; ++index) {
			listed = listed || ReferenceEquals(terrain, Terrain.GetEnabled(index));
		}
		Check.True(listed, "listed while enabled");
		Check.True(Gone(Terrain.GetEnabled(Terrain.EnabledCount)), "nothing past the count");

		AABB bounds = terrain.WorldBounds;
		Check.True(bounds.min.x <= inside.x && bounds.max.x >= inside.x && bounds.min.z <= inside.z && bounds.max.z >= inside.z, "bounds cover the region");
		Check.True(terrain.ResidentPageCount > 0 && terrain.WantedPageCount > 0, "pages counted");

		terrain.SetEnabled(false);
		Check.Equal(before, Terrain.EnabledCount);
		Check.True(Gone(Terrain.FindAt(inside)), "disabled terrain not found");
		Retire(owner);
	}

	[ConformanceTest]
	internal static void EventsReachScripts() {
		int loaded = 0;
		int unloaded = 0;
		Terrain? heard = null;
		AABB box = default;
		ulong onLoad = TerrainEvents.SubscribeRegionLoaded(region => {
			++loaded;
			heard = region.Terrain;
			box = region.Bounds;
		});
		ulong onDrop = TerrainEvents.SubscribeRegionUnloaded(region => ++unloaded);
		Terrain terrain = Ground(out SceneObject owner);
		try {
			Vec3 corner = PLACE + new Vec3(512f, 0f, 512f);
			Check.True(terrain.LoadRegion(corner, 4f), "region loaded");
			Check.Equal(4, loaded);
			Check.Same(terrain, heard);
			Near(256f, box.max.x - box.min.x, 1e-3f, "page width");
			Check.Equal(0, unloaded);
			owner.SetActive(false);
			Check.Equal(4, unloaded);
		} finally {
			EngineEvents.Unsubscribe(onLoad);
			EngineEvents.Unsubscribe(onDrop);
			Retire(owner);
		}
	}

	[ConformanceTest]
	internal static void DetailSettingsRoundTrip() {
		SceneObject owner = SceneSystem.CreateObject("Meadow");
		owner.WorldPosition = PLACE;
		Terrain terrain = owner.AddComponent<Terrain>();
		Check.True(terrain.DrawDetailsAndTrees, "details drawn by default");
		Check.Equal(80f, terrain.DetailDistance);
		Check.Equal(1f, terrain.DetailDensityScale);
		Check.Equal(1000f, terrain.TreeDistance);
		Check.Equal(0.5f, terrain.WindSpeed);
		Check.Equal(0.5f, terrain.WindSize);
		Check.Equal(0.5f, terrain.WindBending);
		Check.Equal(0u, terrain.DetailInstanceCount);

		terrain.DrawDetailsAndTrees = false;
		terrain.DetailDistance = 40f;
		terrain.DetailDensityScale = 0.25f;
		terrain.TreeDistance = 600f;
		terrain.WindSpeed = 0.75f;
		terrain.WindSize = 0.25f;
		terrain.WindBending = 1f;
		terrain.WindTint = new Color(1f, 0.9f, 0.5f, 1f);
		Check.True(!terrain.DrawDetailsAndTrees, "switch");
		Check.Equal(40f, terrain.DetailDistance);
		Check.Equal(0.25f, terrain.DetailDensityScale);
		Check.Equal(600f, terrain.TreeDistance);
		Check.Equal(0.75f, terrain.WindSpeed);
		Check.Equal(0.25f, terrain.WindSize);
		Check.Equal(1f, terrain.WindBending);
		Check.Equal(new Color(1f, 0.9f, 0.5f, 1f), terrain.WindTint);

		terrain.DetailDistance = 5000f;
		terrain.DetailDensityScale = 2f;
		terrain.WindSpeed = -1f;
		Check.Equal(1000f, terrain.DetailDistance);
		Check.Equal(1f, terrain.DetailDensityScale);
		Check.Equal(0f, terrain.WindSpeed);
		Retire(owner);
	}

	[ConformanceTest]
	internal static void DetailKindsRoundTrip() {
		ulong assetId = BindingProbe.MakeAsset("TerrainAsset");
		TerrainAsset asset = ObjectCache.Find<TerrainAsset>(assetId)!;
		Check.Equal(0, asset.Details.Length);
		using TerrainDetail grass = new();
		Check.True(grass.IsFree, "a new kind is a free place");
		Check.Equal(TerrainDetailMode.Grass, grass.Mode);
		Check.Equal(4f, grass.Density);
		ulong textureId = BindingProbe.MakeAsset("TextureAsset");
		Texture texture = ObjectCache.Find<Texture>(textureId)!;
		grass.Texture = texture;
		grass.Density = 8f;
		grass.MinWidth = 0.2f;
		grass.MaxWidth = 0.4f;
		grass.MinHeight = 0.3f;
		grass.MaxHeight = 0.6f;
		grass.HealthyColor = new Color(0.1f, 0.8f, 0.2f, 1f);
		grass.DryColor = new Color(0.7f, 0.6f, 0.3f, 1f);
		grass.NoiseSpread = 12f;
		grass.AlignToGround = 0.5f;
		grass.Seed = 9;
		grass.CastShadows = true;
		grass.Bending = 0.25f;
		Check.True(!grass.IsFree, "a kind with a texture");
		using TerrainDetail rock = new();
		rock.Mode = TerrainDetailMode.Mesh;
		ulong meshId = BindingProbe.MakeMesh(0);
		Mesh mesh = ObjectCache.Find<Mesh>(meshId)!;
		rock.Mesh = mesh;
		ulong materialId = BindingProbe.MakeAsset("MaterialAsset");
		Material moss = ObjectCache.Find<Material>(materialId)!;
		Check.True(Gone(rock.Material), "no material on a new kind");
		rock.Material = moss;

		using TerrainDetail free = new();
		asset.Details = [grass, free, rock];
		TerrainDetail[] listed = asset.Details;
		Check.Equal(3, listed.Length);
		Check.True(ReferenceEquals(texture, listed[0].Texture), "texture kept");
		Check.Equal(8f, listed[0].Density);
		Check.Equal(0.2f, listed[0].MinWidth);
		Check.Equal(0.4f, listed[0].MaxWidth);
		Check.Equal(0.3f, listed[0].MinHeight);
		Check.Equal(0.6f, listed[0].MaxHeight);
		Check.Equal(new Color(0.1f, 0.8f, 0.2f, 1f), listed[0].HealthyColor);
		Check.Equal(new Color(0.7f, 0.6f, 0.3f, 1f), listed[0].DryColor);
		Check.Equal(12f, listed[0].NoiseSpread);
		Check.Equal(0.5f, listed[0].AlignToGround);
		Check.Equal(9u, listed[0].Seed);
		Check.True(listed[0].CastShadows, "shadows kept");
		Check.Equal(0.25f, listed[0].Bending);
		Check.True(listed[1].IsFree, "free place kept");
		Check.Equal(TerrainDetailMode.Mesh, listed[2].Mode);
		Check.True(ReferenceEquals(mesh, listed[2].Mesh) && Gone(listed[2].Texture), "mesh kept");
		Check.True(ReferenceEquals(moss, listed[2].Material) && Gone(listed[0].Material), "material kept");
		listed[2].Material = null;
		Check.True(Gone(asset.Details[2].Material), "material cleared");
		listed[0].Density = 1f;
		Check.Equal(1f, asset.Details[0].Density);
		asset.Details = [];
		Check.Equal(0, asset.Details.Length);
		BindingProbe.FreeAsset(materialId);
		BindingProbe.FreeAsset(meshId);
		BindingProbe.FreeAsset(textureId);
		BindingProbe.FreeAsset(assetId);
	}

	[ConformanceTest]
	internal static void AssetFieldsRoundTrip() {
		ulong assetId = BindingProbe.MakeAsset("TerrainAsset");
		TerrainAsset asset = ObjectCache.Find<TerrainAsset>(assetId)!;
		Check.Equal(1f, asset.Spacing);
		Check.Equal(-128f, asset.HeightBase);
		Check.Equal(1f / 128f, asset.HeightStep);
		Check.Equal(4u, asset.TilePages);
		asset.Spacing = 0.5f;
		asset.HeightBase = -64f;
		asset.HeightStep = 1f / 256f;
		asset.TilePages = 2;
		Check.Equal(0.5f, asset.Spacing);
		Check.Equal(-64f, asset.HeightBase);
		Check.Equal(1f / 256f, asset.HeightStep);
		Check.Equal(2u, asset.TilePages);

		Check.Equal(0u, asset.TileCount);
		EngineGuid tile = new() { low = 5, high = 6 };
		Check.True(asset.SetTile(2, -3, tile) && !asset.SetTile(1, 1, default), "tile set once");
		Check.True(asset.FindTile(2, -3, out EngineGuid found) && found.low == 5 && found.high == 6, "tile found");
		Check.True(asset.GetTile(0, out TerrainTileRef entry) && entry.x == 2 && entry.z == -3 && entry.tile.low == 5, "tile listed");
		Check.True(!asset.GetTile(1, out entry), "nothing past the count");
		Check.Equal(1, asset.Tiles.Length);
		Check.True(asset.RemoveTile(2, -3) && !asset.RemoveTile(2, -3), "tile removed once");
		asset.Tiles = new[] { "0 0 " + new string('1', 16) + "-" + new string('2', 16) };
		Check.Equal(1u, asset.TileCount);

		ulong layerId = BindingProbe.MakeAsset("TerrainLayer");
		TerrainLayer layer = ObjectCache.Find<TerrainLayer>(layerId)!;
		Check.True(Gone(layer.ColorTexture) && Gone(layer.NormalTexture) && Gone(layer.MaskTexture), "no textures");
		Check.Equal(Color.White, layer.Tint);
		Check.Equal(new Vec2(2f, 2f), layer.Size);
		layer.Tint = new Color(1f, 0.5f, 0.25f, 1f);
		layer.NormalScale = 2f;
		layer.Metallic = 0.25f;
		layer.Smoothness = 0.75f;
		layer.Size = new Vec2(4f, 8f);
		layer.Offset = new Vec2(1f, 2f);
		layer.Triplanar = true;
		layer.HeightBias = -0.5f;
		layer.Surface = "Gravel";
		Check.Equal(new Color(1f, 0.5f, 0.25f, 1f), layer.Tint);
		Check.Equal(2f, layer.NormalScale);
		Check.Equal(0.25f, layer.Metallic);
		Check.Equal(0.75f, layer.Smoothness);
		Check.Equal(new Vec2(4f, 8f), layer.Size);
		Check.Equal(new Vec2(1f, 2f), layer.Offset);
		Check.True(layer.Triplanar, "triplanar");
		Check.Equal(-0.5f, layer.HeightBias);
		Check.Equal("Gravel", layer.Surface);
		ulong textureId = BindingProbe.MakeAsset("TextureAsset");
		Texture texture = ObjectCache.Find<Texture>(textureId)!;
		layer.ColorTexture = texture;
		layer.NormalTexture = texture;
		layer.MaskTexture = texture;
		Check.True(ReferenceEquals(texture, layer.ColorTexture) && ReferenceEquals(texture, layer.NormalTexture) && ReferenceEquals(texture, layer.MaskTexture),
				   "textures set");
		layer.ColorTexture = null;
		Check.True(Gone(layer.ColorTexture), "texture cleared");

		asset.Layers = new[] { layer, layer };
		Check.Equal(2, asset.Layers.Length);
		Check.Same(layer, asset.Layers[1]);
		asset.Layers = Array.Empty<TerrainLayer>();

		ulong tileId = BindingProbe.MakeAsset("TerrainTileAsset");
		TerrainTileAsset tileAsset = ObjectCache.Find<TerrainTileAsset>(tileId)!;
		Check.True(tileAsset.TileX == 0 && tileAsset.TileZ == 0 && tileAsset.TilePages == 0, "unread tile");
		BindingProbe.FreeAsset(tileId);
		BindingProbe.FreeAsset(textureId);
		BindingProbe.FreeAsset(layerId);
		BindingProbe.FreeAsset(assetId);
	}

	[ConformanceTest]
	internal static void ViewerFieldsRoundTrip() {
		SceneObject owner = SceneSystem.CreateObject("Viewer");
		owner.WorldPosition = PLACE;
		uint before = TerrainViewer.EnabledCount;
		TerrainViewer viewer = owner.AddComponent<TerrainViewer>();
		Check.Equal(before + 1, TerrainViewer.EnabledCount);
		Check.True(viewer.Pages && viewer.Collision, "follows by default");
		Check.Equal(1f, viewer.RadiusScale);
		viewer.Pages = false;
		viewer.Collision = false;
		viewer.RadiusScale = 0.5f;
		Check.True(!viewer.Pages && !viewer.Collision, "switches");
		Check.Equal(0.5f, viewer.RadiusScale);
		bool listed = false;
		for (uint index = 0; index < TerrainViewer.EnabledCount; ++index) {
			listed = listed || ReferenceEquals(viewer, TerrainViewer.GetEnabled(index));
		}
		Check.True(listed, "listed while enabled");
		Check.True(Gone(TerrainViewer.GetEnabled(TerrainViewer.EnabledCount)), "nothing past the count");
		Retire(owner);
		Check.Equal(before, TerrainViewer.EnabledCount);
	}

	[ConformanceTest]
	internal static void CopiesAndReadsPages() {
		Terrain terrain = Ground(out SceneObject owner);
		Check.Equal(256f, terrain.PageSize);
		ushort[] heights = new ushort[Terrain.TERRAIN_PAGE_SAMPLES * Terrain.TERRAIN_PAGE_SAMPLES];
		byte[] surface = new byte[Terrain.TERRAIN_PAGE_CELLS * Terrain.TERRAIN_PAGE_CELLS];
		Check.True(!terrain.IsPageLoaded(1, 1) && !terrain.CopyPage(1, 1, heights, surface), "page not resident");
		Check.True(terrain.ReadPage(1, 1, heights, surface), "page read");
		Check.True(!terrain.ReadPage(1, 1, heights.AsSpan(0, 10), surface) && !terrain.ReadPage(1, 1, heights, surface.AsSpan(0, 10)), "short spans refused");
		ushort[] copied = new ushort[heights.Length];
		Check.True(terrain.ReadPage(1, 1, copied, default), "surface left out");
		Check.True(copied.AsSpan().SequenceEqual(heights), "same heights");

		Vec3 spot = PLACE + new Vec3(300f, 0f, 400f);
		Check.True(terrain.LoadRegion(spot, 1f) && terrain.IsPageLoaded(1, 1), "page resident");
		Array.Clear(copied);
		Check.True(terrain.CopyPage(1, 1, copied, surface), "page copied");
		Check.True(copied.AsSpan().SequenceEqual(heights), "copy matches the read");
		Check.True(terrain.SampleHeight(spot, out float height), "height read");
		TerrainAsset asset = terrain.Asset!;
		Near(asset.HeightBase + asset.HeightStep * copied[144 * Terrain.TERRAIN_PAGE_SAMPLES + 44], height, 1e-3f, "height of the sample");

		Check.Equal(0f, terrain.CollisionDistance);
		terrain.CollisionDistance = 100f;
		Check.Equal(100f, terrain.CollisionDistance);
		terrain.CollisionDistance = 1e9f;
		Check.Equal(16384f, terrain.CollisionDistance);
		terrain.CollisionDistance = -5f;
		Check.Equal(0f, terrain.CollisionDistance);
		Check.True(terrain.CollisionPageCount == 0 && !terrain.GetCollisionPage(0, out _), "no collision page");
		Retire(owner);
	}
	[ConformanceTest]
	internal static void AllTreesLoadWithoutViewers() {
		Terrain terrain = Ground(out SceneObject owner);
		Check.True(!terrain.LoadAllTrees, "off by default");
		terrain.TreeDistance = 0f;
		terrain.LoadAllTrees = true;
		try {
			PhysicsTests.Step(1);
			Check.True(terrain.LoadAllTrees, "on");
			Check.Equal(3u, terrain.TreeCount);
			Check.Equal(3, terrain.FindTrees(PLACE + GROVE, 50f).Length);
		} finally {
			Retire(owner);
		}
	}

	[ConformanceTest]
	internal static void TreesAreFoundAndHidden() {
		int cells = 0;
		Terrain? heard = null;
		AABB box = default;
		ulong onCell = TerrainEvents.SubscribeTreeCellLoaded(region => {
			++cells;
			heard = region.Terrain;
			box = region.Bounds;
		});
		Terrain terrain = Ground(out SceneObject owner);
		Vec3 grove = PLACE + GROVE;
		SceneObject eye = SceneSystem.CreateObject("TreeEye");
		eye.WorldPosition = grove;
		eye.AddComponent<TerrainViewer>().Collision = false;
		try {
			PhysicsTests.Step(1);
			Check.Equal(3u, terrain.TreeCount);
			Check.Equal(1, cells);
			Check.Same(terrain, heard);
			TerrainTree[] found = terrain.FindTrees(grove, 50f);
			Check.Equal(3, found.Length);
			foreach (TerrainTree tree in found) {
				Check.True(terrain.SampleHeight(tree.position, out float ground), "ground under a tree");
				Near(ground, tree.position.y, 0.01f, "tree on the ground");
				Check.True(box.min.x <= tree.position.x && box.max.x >= tree.position.x && box.min.z <= tree.position.z && box.max.z >= tree.position.z,
						   "tree inside the cell's bounds");
				Check.Equal(0u, tree.kind);
				Check.Equal(1f, tree.widthScale);
				Check.True(!terrain.IsTreeHidden(tree.id), "shown");
			}
			Check.Equal(1, terrain.FindTrees(PLACE + new Vec3(600.5f, 0f, 600.5f), 2f).Length);
			Check.Equal(0, terrain.FindTrees(grove, -1f).Length);
			ulong revision = terrain.TreeRevision;
			Check.True(terrain.SetTreeHidden(found[0].id, true) && terrain.IsTreeHidden(found[0].id), "hidden");
			Check.Equal(2, terrain.FindTrees(grove, 50f).Length);
			Check.True(terrain.TreeRevision != revision, "revision moved");
			Check.True(terrain.SetTreeHidden(found[0].id, false) && !terrain.IsTreeHidden(found[0].id), "shown again");
			Check.Equal(3, terrain.FindTrees(grove, 50f).Length);
			Check.True(!terrain.SetTreeHidden(0x7FFFFFFFFFFF0000ul, true), "no tree there");
		} finally {
			EngineEvents.Unsubscribe(onCell);
			Retire(eye);
			Retire(owner);
		}
	}

	[ConformanceTest]
	internal static void TreeKindsRoundTrip() {
		ulong assetId = BindingProbe.MakeAsset("TerrainAsset");
		TerrainAsset asset = ObjectCache.Find<TerrainAsset>(assetId)!;
		Check.Equal(0, asset.Trees.Length);
		Prefab post = AnimationTests.Stored<Prefab>("project://Assets/Post.prefab");
		using TerrainTreeKind pine = new();
		Check.True(pine.IsFree && Gone(pine.Prefab), "a new kind is a free place");
		pine.Prefab = post;
		Check.True(!pine.IsFree && ReferenceEquals(post, pine.Prefab), "prefab set");
		using TerrainTreeKind free = new();
		asset.Trees = [pine, free];
		TerrainTreeKind[] listed = asset.Trees;
		Check.Equal(2, listed.Length);
		Check.Same(post, listed[0].Prefab);
		Check.True(listed[1].IsFree, "free place kept");
		listed[0].Prefab = null;
		Check.True(asset.Trees[0].IsFree, "cleared through the list");
		asset.Trees = [];
		Check.Equal(0, asset.Trees.Length);
		BindingProbe.FreeAsset(assetId);
	}
}
