using System;

using Shalltear.Editor;
using Shalltear.Interop;

namespace Shalltear.Conformance;

static class TerrainEditingProbe {
	const string EDITED = "project://Assets/Edited.slterrain";

	static bool Gone(EngineObject? value) {
		return value == null;
	}

	static TerrainAsset Edited() {
		TerrainAsset? terrain = AssetDatabase.LoadAsset(EDITED) as TerrainAsset;
		if (Gone(terrain)) {
			throw new ConformanceFailure("no TerrainAsset at " + EDITED);
		}
		return terrain!;
	}

	static RectI Samples(int x, int z, int width, int height) {
		return new RectI { position = new Vec2I(x, z), size = new Vec2I(width, height) };
	}

	[ConformanceTest]
	internal static void HeightsCross() {
		TerrainAsset terrain = Edited();
		RectI samples = Samples(100, 200, 3, 2);
		float[] raised = [12f, 12f, 12f, 12f, 12f, 12f];
		Check.True(TerrainEditing.GetHeights(terrain, samples, out float[] before), "heights before");
		uint depth = UndoSystem.UndoDepth;
		TerrainEditing.BeginEdit("Script Edit");
		Check.True(TerrainEditing.SetHeights(terrain, samples, raised), "heights set");
		Check.True(TerrainEditing.SetHeights(terrain, Samples(400, 400, 3, 2), raised), "2nd place set");
		TerrainEditing.EndEdit();
		Check.Equal(depth + 1, UndoSystem.UndoDepth);
		Check.Equal("Script Edit", UndoSystem.UndoLabel);
		Check.True(TerrainEditing.GetHeights(terrain, samples, out float[] read), "heights read");
		Check.Equal(6, read.Length);
		Check.True(MathF.Abs(read[4] - 12f) < 0.01f, "read back " + read[4]);
		Check.True(!TerrainEditing.SetHeights(terrain, Samples(9000, 9000, 3, 2), raised), "outside the tiles");
		Check.True(!TerrainEditing.SetHeights(terrain, samples, [1f, 2f]), "short span");
		Check.True(UndoSystem.Undo(), "undone");
		Check.True(TerrainEditing.GetHeights(terrain, samples, out read), "read after undo");
		Check.Equal(before[4], read[4]);
		UndoSystem.Clear();
	}

	[ConformanceTest]
	internal static void WeightsCross() {
		TerrainAsset terrain = Edited();
		RectI samples = Samples(300, 300, 2, 2);
		Check.True(TerrainEditing.SetWeights(terrain, 1, samples, [200, 200, 200, 200]), "weights set");
		Check.True(TerrainEditing.GetWeights(terrain, 1, samples, out byte[] rock), "rock read");
		Check.Equal(200, (int)rock[3]);
		Check.True(TerrainEditing.GetWeights(terrain, 0, samples, out byte[] grass), "grass read");
		Check.Equal(55, (int)grass[0]);
		Check.True(!TerrainEditing.GetWeights(terrain, 2, samples, out _), "no 3rd layer");
		UndoSystem.Clear();
	}

	[ConformanceTest]
	internal static void HolesCross() {
		TerrainAsset terrain = Edited();
		RectI samples = Samples(500, 500, 2, 1);
		Check.True(TerrainEditing.SetHoles(terrain, samples, [1, 0]), "holes set");
		Check.True(TerrainEditing.GetHoles(terrain, samples, out byte[] holes), "holes read");
		Check.Equal(255, (int)holes[0]);
		Check.Equal(0, (int)holes[1]);
		UndoSystem.Clear();
	}

	[ConformanceTest]
	internal static void TilesCross() {
		TerrainAsset terrain = Edited();
		Check.True(TerrainEditing.AddTile(terrain, 1, 0), "tile added");
		Check.True(!TerrainEditing.AddTile(terrain, 1, 0), "listed tile");
		Check.Equal(2u, terrain.TileCount);
		Check.True(TerrainEditing.RemoveTile(terrain, 1, 0), "tile removed");
		Check.True(!TerrainEditing.RemoveTile(terrain, 0, 0), "last tile");
		Check.Equal(1u, terrain.TileCount);
		UndoSystem.Clear();
	}
}
