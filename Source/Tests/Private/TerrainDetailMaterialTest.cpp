#include "TestsPCH.h"

#ifndef SHALLTEAR_SHARED

#include "Checkout.h"
#include "DeviceLossHarness.h"
#include "TerrainDetailFixture.h"
#include "TestImages.h"

#include "Shalltear/Core/Asset/PakFormat.h"

#include "Details/DetailDraws.h"
#include "TerrainShaders.h"

#include <algorithm>
#include <fstream>
#include <memory>
#include <sstream>

using namespace Shalltear;
using namespace TerrainTest;

namespace {

	constexpr const char* NO_DEVICE = "no Vulkan device or engine shaders didn't import";
	const Vec3 Target(100.0f, 0.0f, 100.0f);
	const Vec3 Eye(100.0f, 6.0f, 88.0f);

	constexpr const char* TEXTURED_SURFACE =
		"#pragma shalltear_template unlit\n"
		"#pragma shalltear_blend opaque\n"
		"#pragma shalltear_depth test_write\n"
		"#pragma shalltear_cull off\n"
		"[[vk::binding(1, 1)]] Texture2D<float4> detailTexture;\n"
		"[[vk::binding(2, 1)]] SamplerState detailTextureSampler;\n"
		"void ShalltearSurfaceFunction(ShalltearSurfaceInput input, inout ShalltearSurface surface) {\n"
		"\tsurface.baseColor = input.isFrontFace ? detailTexture.Sample(detailTextureSampler, input.uv).rgb : float3(0.0, 0.0, 0.0);\n"
		"}\n";

	bool Reddish(const Color32& color) { return color.r > color.g + 60 && color.r > color.b + 60; }
	bool Bluish(const Color32& color) { return color.b > color.r + 60 && color.b > color.g + 60; }

	template <typename Pick>
	u32 Count(const Vector<u8>& pixels, Pick pick) {
		u32 count = 0;
		for (size_t at = 0; at + 3 < pixels.size(); at += 4) {
			count += pick(Color32(pixels[at], pixels[at + 1], pixels[at + 2], pixels[at + 3])) ? 1u : 0u;
		}
		return count;
	}

	u32 Unlike(const Vector<u8>& a, const Vector<u8>& b, i32 levels) {
		u32 count = a.size() == b.size() ? 0u : ~0u;
		for (size_t at = 0; at + 3 < a.size() && at + 3 < b.size(); at += 4) {
			bool far = false;
			for (size_t channel = 0; channel < 3; ++channel) {
				far = far || std::abs(static_cast<i32>(a[at + channel]) - static_cast<i32>(b[at + channel])) > levels;
			}
			count += far ? 1u : 0u;
		}
		return count;
	}

	class TerrainDetailMaterialTest : public TerrainDetailFixture {
	protected:
		void TearDown() override {
			if (_view != INVALID_VIEW_TARGET) {
				RenderSystem::DestroyViewTarget(_view);
				_view = INVALID_VIEW_TARGET;
			}
			TerrainDetailFixture::TearDown();
			_log.reset();
		}

		TerrainDetail& Kind() { return _asset->details[0]; }

		MaterialAsset* Lit(const char* file, const Color& color) {
			return LoadMaterial(file, Guid::FromString(LIT_SHADER_ID),
								"\t\"floats\": { \"roughness\": 0.9, \"metallic\": 0 },\n\t\"colors\": { \"baseColor\": [" + std::to_string(color.r) + ", " +
									std::to_string(color.g) + ", " + std::to_string(color.b) + ", 1] }");
		}

		TextureAsset* Tinted(const char* file, const u8 (&rgba)[4]) {
			TestImages::WriteTGA(_root / file, rgba);
			return static_cast<TextureAsset*>(AssetDatabase::LoadAsset(Path(str("project://") + file)));
		}

		void UseMesh(PrimitiveShape shape, f32 size) {
			TerrainDetail& kind = Kind();
			kind.mode = TerrainDetailMode::Mesh;
			kind.mesh = Handle<MeshAsset>(static_cast<MeshAsset*>(AssetDatabase::LoadAsset(Path(GetPrimitiveMeshPath(shape)))));
			kind.minWidth = kind.maxWidth = kind.minHeight = kind.maxHeight = size;
			kind.healthyColor = kind.dryColor = Color::White();
		}

		bool Open(Shape shape, const Vec3& eye, f32 distance, bool shadows = false, const Vec3& sun = Vec3(50.0f, 30.0f, 0.0f)) {
			_scene = SceneSystem::CreateScene("Meadow");
			AddSun(_scene, sun, shadows);
			MakeTerrain(_scene, shape, 1);
			_terrain->SetDetailDistance(distance);
			_terrain->SetWindBending(0.0f);
			_view = RenderSystem::CreateViewTarget({128, 128});
			_desc = Oblique(eye, eye + (Target - Eye));
			return Settle(eye) && _view != INVALID_VIEW_TARGET && SettleLayers(_view, _desc) && SettleDetails(_view, _desc);
		}

		Vector<u8> Picture() {
			Vector<u8> pixels{GetMemoryResource(MemTag::Graphics)};
			EXPECT_TRUE(Draw(_view, _desc, pixels, _size));
			return pixels;
		}

		Vector<u8> PictureWith(MaterialAsset* material) {
			Kind().material = Handle<MaterialAsset>(material);
			return Picture();
		}

		u32 Covered(const Vector<u8>& pixels) {
			const f32 density = _terrain->GetDetailDensityScale();
			_terrain->SetDetailDensityScale(0.0f);
			const Vector<u8> bare = Picture();
			_terrain->SetDetailDensityScale(density);
			return Unlike(pixels, bare, 6);
		}

		bool Ships(const Guid& guid) const {
			Vector<u8> descriptor{GetMemoryResource(MemTag::Asset)};
			Vector<u8> payload{GetMemoryResource(MemTag::Asset)};
			PakStringPool strings;
			CookWriter out(descriptor, strings);
			CookWriter streamed(payload, strings);
			EXPECT_TRUE(_asset->Cook(out, streamed));
			const Vector<Guid>& refs = out.GetReferences();
			return std::find(refs.begin(), refs.end(), guid) != refs.end();
		}

		void Listen() { _log = std::make_unique<DeviceLossTest::ScopedLog>(); }

		Handle<Scene> _scene;
		ViewTargetId _view = INVALID_VIEW_TARGET;
		ViewDesc _desc;
		Vec2I _size{};
		std::unique_ptr<DeviceLossTest::ScopedLog> _log;
	};

} // anonymous namespace

TEST(DetailDrawsTest, RangesBelongToTheirView) {
	TerrainImpl::DetailDraws draws;
	const Vec3 viewpoint(1.0f, 2.0f, 3.0f);
	EXPECT_TRUE(draws.GetRanges(viewpoint).empty());
	draws.BeginView(viewpoint);
	draws.AddRange({});
	EXPECT_EQ(draws.GetRanges(viewpoint).size(), 1u);
	EXPECT_TRUE(draws.GetRanges(Vec3(1.0f, 2.0f, 3.5f)).empty());
}

TEST_F(TerrainDetailMaterialTest, LitSurfaceMatchesTheEngineLook) {
	if (!Ready()) {
		GTEST_SKIP() << NO_DEVICE;
	}
	PaintSquare();
	AddGrass(White(), 3.0f);
	Kind().dryColor = Color(0.9f, 0.3f, 0.1f);
	ASSERT_TRUE(Open(Shape::Level, Eye, 60.0f));
	const Vector<u8> engine = Picture();
	const u32 covered = Covered(engine);
	ASSERT_GT(covered, 300u);
	const Vector<u8> surface = PictureWith(Lit("White.mat", Color::White()));
	EXPECT_LE(Unlike(engine, surface, 3), covered / 50);
}

TEST_F(TerrainDetailMaterialTest, SlopeLightsSurfacesLikeTheEngine) {
	if (!Ready()) {
		GTEST_SKIP() << NO_DEVICE;
	}
	PaintSquare();
	AddGrass(White(), 3.0f);
	const Vec3 eye(100.0f, 51.0f, 88.0f);
	ASSERT_TRUE(Open(Shape::Slope, eye, 60.0f));
	const Vector<u8> engine = Picture();
	const Vector<u8> surface = PictureWith(Lit("White.mat", Color::White()));
	u32 both = 0;
	u32 unlike = 0;
	for (size_t at = 0; at + 3 < engine.size(); at += 4) {
		if (IsGreen(Color32(engine[at], engine[at + 1], engine[at + 2], 255)) && IsGreen(Color32(surface[at], surface[at + 1], surface[at + 2], 255))) {
			++both;
			unlike += std::abs(static_cast<i32>(engine[at + 1]) - static_cast<i32>(surface[at + 1])) > 3 ? 1u : 0u;
		}
	}
	EXPECT_GT(both, 300u);
	EXPECT_LE(unlike, both / 50);
}

TEST_F(TerrainDetailMaterialTest, MeshDetailShowsItsTexture) {
	if (!Ready()) {
		GTEST_SKIP() << NO_DEVICE;
	}
	u8 halves[8 * 8 * 4];
	for (u32 at = 0; at < 64; ++at) {
		const bool left = at % 8 < 4;
		const u8 texel[4] = {left ? u8{255} : u8{0}, 0, left ? u8{0} : u8{255}, 255};
		std::copy_n(texel, 4, halves + at * 4);
	}
	TestImages::WriteTGA(_root / "Halves.tga", 8, 8, halves);
	Asset* texture = AssetDatabase::LoadAsset(Path("project://Halves.tga"));
	ASSERT_NE(texture, nullptr);
	Asset* unlit = AssetDatabase::LoadAsset(Path("engine://Shaders/Unlit.hlsl"));
	ASSERT_NE(unlit, nullptr);
	MaterialAsset* material = LoadMaterial("Halves.mat", unlit->assetId, "\t\"textures\": { \"baseColorTexture\": \"" + texture->assetId.ToString() + "\" }");
	PaintSquare();
	AddGrass(White(), 0.5f);
	UseMesh(PrimitiveShape::Cube, 0.8f);
	ASSERT_TRUE(Open(Shape::Level, Eye, 60.0f));
	const Vector<u8> plain = Picture();
	EXPECT_EQ(Count(plain, Reddish) + Count(plain, Bluish), 0u);
	const Vector<u8> textured = PictureWith(material);
	EXPECT_GT(Count(textured, Reddish), 100u);
	EXPECT_GT(Count(textured, Bluish), 100u);
	material->SetTexture("baseColorTexture", Guid{});
	const Vector<u8> bare = Picture();
	EXPECT_EQ(Count(bare, Reddish) + Count(bare, Bluish), 0u);
}

TEST_F(TerrainDetailMaterialTest, CutoutSurfaceMatchesTheEngineLook) {
	if (!Ready() || !CompilerAvailable()) {
		GTEST_SKIP() << "no Vulkan device, engine shaders or shader compiler";
	}
	u8 blade[16 * 16 * 4];
	for (u32 at = 0; at < 256; ++at) {
		const u32 x = at % 16;
		const u32 y = at / 16;
		const bool inside = x >= (15 - y) / 2 && x <= 15 - (15 - y) / 3;
		const u8 texel[4] = {255, static_cast<u8>(120 + y * 8), 120, inside ? u8{255} : u8{0}};
		std::copy_n(texel, 4, blade + at * 4);
	}
	TestImages::WriteTGA(_root / "Blade.tga", 16, 16, blade);
	auto* texture = static_cast<TextureAsset*>(AssetDatabase::LoadAsset(Path("project://Blade.tga")));
	ASSERT_NE(texture, nullptr);
	PaintSquare();
	AddGrass(texture, 3.0f);
	ASSERT_TRUE(Open(Shape::Level, Eye, 60.0f));
	const Vector<u8> engine = Picture();
	const u32 covered = Covered(engine);
	ASSERT_GT(covered, 300u);
	MaterialAsset* cutout = LoadMaterial("Cutout.mat", Guid::FromString(LIT_SHADER_ID),
										 "\t\"alphaClip\": 0.5,\n\t\"cull\": \"off\",\n\t\"floats\": { \"roughness\": 0.9, \"metallic\": 0 },\n\t\"colors\": { \"baseColor\": [1, 1, 1, 1] }");
	ASSERT_NE(cutout, nullptr);
	const Vector<u8> surface = PictureWith(cutout);
	EXPECT_LE(Unlike(engine, surface, 3), covered / 50);
	const Vector<u8> solid = PictureWith(Lit("Solid.mat", Color::White()));
	EXPECT_GT(Covered(solid), covered + covered / 8);
}

TEST_F(TerrainDetailMaterialTest, SharedMaterialDrawsEachTexture) {
	if (!Ready()) {
		GTEST_SKIP() << NO_DEVICE;
	}
	_details = [](u16 kind, i64 x, i64 z) {
		const bool inside = x >= SQUARE_LOW && x <= SQUARE_HIGH && z >= SQUARE_LOW && z <= SQUARE_HIGH;
		return inside && (x < 100) == (kind == 0) ? u8{255} : u8{0};
	};
	_detailKinds = 2;
	MaterialAsset* material = LoadUnlitColor("Shared.mat", Color::White());
	ASSERT_NE(material, nullptr);
	AddGrass(Tinted("Red.tga", {255, 0, 0, 255}), 3.0f);
	AddGrass(Tinted("Blue.tga", {0, 0, 255, 255}), 3.0f);
	for (TerrainDetail& kind : _asset->details) {
		kind.healthyColor = kind.dryColor = Color::White();
		kind.material = Handle<MaterialAsset>(material);
	}
	ASSERT_TRUE(Open(Shape::Level, Eye, 60.0f));
	const Vector<u8> pixels = Picture();
	EXPECT_GT(Count(pixels, Reddish), 150u);
	EXPECT_GT(Count(pixels, Bluish), 150u);
	EXPECT_FALSE(material->HasTexture("baseColorTexture"));
}

TEST_F(TerrainDetailMaterialTest, SurfaceFadesWithDistance) {
	if (!Ready()) {
		GTEST_SKIP() << NO_DEVICE;
	}
	PaintSquare();
	AddGrass(White(), 2.0f);
	Kind().material = Handle<MaterialAsset>(LoadUnlitColor("Green.mat", Color::White()));
	const Vec3 back = Vec3(0.0f, 0.5f, -1.0f).Normalized();
	ASSERT_TRUE(Open(Shape::Level, Target + back * 12.0f, 30.0f));
	u32 first = 0;
	u32 previous = 0;
	u32 largestDrop = 0;
	for (u32 step = 0; step <= 260; ++step) {
		_desc = ObliqueFlat(Target + back * (12.0f + static_cast<f32>(step) * 0.1f), Target, 10.0f);
		const u32 count = CountGreen(Picture());
		first = step == 0 ? count : first;
		largestDrop = std::max(largestDrop, previous > count ? previous - count : 0u);
		previous = count;
	}
	EXPECT_GT(first, 200u);
	EXPECT_LE(static_cast<f32>(largestDrop), static_cast<f32>(first) * 0.03f);
	EXPECT_EQ(previous, 0u);
}

TEST_F(TerrainDetailMaterialTest, MaterialEditIsDrawnNextFrame) {
	if (!Ready()) {
		GTEST_SKIP() << NO_DEVICE;
	}
	PaintSquare();
	AddGrass(White(), 3.0f);
	Kind().healthyColor = Kind().dryColor = Color::White();
	ASSERT_TRUE(Open(Shape::Level, Eye, 60.0f));
	MaterialAsset* material = LoadUnlitColor("Edited.mat", Color(1.0f, 0.0f, 0.0f));
	ASSERT_NE(material, nullptr);
	const u32 red = Count(PictureWith(material), Reddish);
	EXPECT_GT(red, 300u);
	material->SetColor("baseColor", Color(0.0f, 0.0f, 1.0f));
	const Vector<u8> edited = Picture();
	EXPECT_EQ(Count(edited, Reddish), 0u);
	EXPECT_EQ(Count(edited, Bluish), red);
	Kind().material = {};
	const Vector<u8> cleared = Picture();
	EXPECT_EQ(Count(cleared, Bluish), 0u);
	EXPECT_GT(Covered(cleared), 300u);
}

TEST_F(TerrainDetailMaterialTest, TwoViewsDrawTheirBlades) {
	if (!Ready()) {
		GTEST_SKIP() << NO_DEVICE;
	}
	PaintSquare();
	AddGrass(White(), 3.0f);
	Kind().material = Handle<MaterialAsset>(LoadUnlitColor("Green.mat", Color::White()));
	ASSERT_TRUE(Open(Shape::Level, Eye, 24.0f));
	const ViewDesc near = _desc;
	const ViewDesc far = Oblique(Vec3(100.0f, 5.0f, 80.5f), Target);
	const ViewTargetId second = RenderSystem::CreateViewTarget({128, 128});
	ASSERT_NE(second, INVALID_VIEW_TARGET);
	const Vector<u8> nearAlone = Picture();
	_desc = far;
	const Vector<u8> farAlone = Picture();
	ASSERT_GT(CountGreen(nearAlone), CountGreen(farAlone) + 200u);
	ASSERT_GT(CountGreen(farAlone), 20u);

	RenderSystem::SubmitView(_view, near);
	RenderSystem::SubmitView(second, far);
	RenderSystem::RenderAll();
	Vector<u8> nearPixels{GetMemoryResource(MemTag::Graphics)};
	Vector<u8> farPixels{GetMemoryResource(MemTag::Graphics)};
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(_view, nearPixels, _size));
	ASSERT_TRUE(RenderSystem::ReadbackViewTarget(second, farPixels, _size));
	EXPECT_TRUE(nearPixels == nearAlone);
	EXPECT_TRUE(farPixels == farAlone);
	RenderSystem::DestroyViewTarget(second);
}

TEST_F(TerrainDetailMaterialTest, SurfaceCastsShadows) {
	if (!Ready()) {
		GTEST_SKIP() << NO_DEVICE;
	}
	PaintSquare();
	AddGrass(White(), 0.4f);
	UseMesh(PrimitiveShape::Cube, 1.0f);
	Kind().healthyColor = Kind().dryColor = Color(0.0f, 1.0f, 0.0f);
	ASSERT_TRUE(Open(Shape::Level, Eye, 60.0f, true));
	const auto shadowed = [this](MaterialAsset* material) {
		Kind().castShadows = false;
		const Vector<u8> open = PictureWith(material);
		Kind().castShadows = true;
		const Vector<u8> shaded = PictureWith(material);
		u32 darker = 0;
		for (size_t at = 0; at + 3 < open.size(); at += 4) {
			darker += !IsGreen(Color32(open[at], open[at + 1], open[at + 2], 255)) && shaded[at] + 12 < open[at] ? 1u : 0u;
		}
		return darker;
	};
	const u32 engine = shadowed(nullptr);
	EXPECT_GT(engine, 40u);
	EXPECT_NEAR(shadowed(LoadUnlitColor("White.mat", Color::White())), engine, engine / 8);
}

TEST_F(TerrainDetailMaterialTest, OffScreenSurfaceCastsIntoTheView) {
	if (!Ready()) {
		GTEST_SKIP() << NO_DEVICE;
	}
	_details = [](u16, i64 x, i64 z) { return x >= 99 && x <= 101 && z >= 124 && z <= 126 ? u8{255} : u8{0}; };
	_detailKinds = 1;
	AddGrass(White(), 2.0f);
	UseMesh(PrimitiveShape::Cube, 1.0f);
	Kind().minHeight = Kind().maxHeight = 12.0f;
	Kind().material = Handle<MaterialAsset>(LoadUnlitColor("White.mat", Color::White()));
	ASSERT_TRUE(Open(Shape::Level, Vec3(100.0f, 6.0f, 112.0f), 60.0f, true, Vec3(20.0f, 0.0f, 0.0f)));
	Vector<u8> pillar = Picture();
	ASSERT_GT(Covered(pillar), 100u);
	_desc = LookingDown(Vec3(100.0f, 6.0f, 143.0f), 5.0f);
	const Vector<u8> open = Picture();
	EXPECT_NE(_terrain->GetCasterRevision({}, 0.0f), 0u);
	Kind().castShadows = true;
	EXPECT_GT(Unlike(open, Picture(), 12), 500u);
	EXPECT_EQ(_terrain->GetCasterRevision({}, 0.0f), 0u);
}

TEST_F(TerrainDetailMaterialTest, SurfaceShadowsReachPastTheTerrain) {
	if (!Ready()) {
		GTEST_SKIP() << NO_DEVICE;
	}
	_details = [](u16, i64 x, i64 z) { return x >= 100 && x <= 102 && z >= 1019 && z <= 1021 ? u8{255} : u8{0}; };
	_detailKinds = 1;
	AddGrass(White(), 2.0f);
	UseMesh(PrimitiveShape::Cube, 1.0f);
	Kind().minHeight = Kind().maxHeight = 16.0f;
	Kind().material = Handle<MaterialAsset>(LoadUnlitColor("White.mat", Color::White()));
	ASSERT_TRUE(Open(Shape::Level, Vec3(101.0f, 6.0f, 1008.0f), 60.0f, true));
	const Handle<SceneObject> floor = SceneSystem::CreateObject("Floor", _scene);
	floor->SetLocalPosition(Vec3(106.0f, 0.0f, 1036.0f));
	ASSERT_NE(AddPart(_scene, floor, "Slab", Lit("Slab.mat", Color::White()), Vec3(20.0f, 0.1f, 20.0f)), nullptr);
	_desc = LookingDown(Vec3(106.0f, 6.0f, 1031.0f), 8.0f);
	const Vector<u8> open = Picture();
	Kind().castShadows = true;
	ASSERT_TRUE(SettleDetails(_view, _desc));
	EXPECT_GT(Unlike(open, Picture(), 12), 500u);
}

TEST_F(TerrainDetailMaterialTest, SurfaceIsDrawnAfterADeviceLoss) {
	if (!Ready()) {
		GTEST_SKIP() << NO_DEVICE;
	}
	PaintSquare();
	AddGrass(White(), 3.0f);
	Kind().material = Handle<MaterialAsset>(LoadUnlitColor("Green.mat", Color::White()));
	ASSERT_TRUE(Open(Shape::Level, Eye, 60.0f));
	const u32 green = CountGreen(Picture());
	ASSERT_GT(green, 300u);
	RHI::Device* device = RenderSystem::GetDevice();
	device->SimulateLoss();
	for (u32 frame = 0; frame < 120 && device->IsLost(); ++frame) {
		RenderSystem::SubmitView(_view, _desc);
		RenderSystem::RenderAll();
		TerrainImpl::TerrainAccess::Tick(*_terrain, 1.0f / 60.0f);
	}
	ASSERT_FALSE(device->IsLost());
	ASSERT_TRUE(SettleLayers(_view, _desc));
	ASSERT_TRUE(SettleDetails(_view, _desc));
	EXPECT_EQ(CountGreen(Picture()), green);
}

TEST_F(TerrainDetailMaterialTest, WindFollowsTheViewClock) {
	if (!Ready()) {
		GTEST_SKIP() << NO_DEVICE;
	}
	PaintSquare();
	AddGrass(White(), 3.0f);
	Kind().bending = 1.0f;
	ASSERT_TRUE(Open(Shape::Level, Eye, 60.0f));
	_terrain->SetWindBending(1.0f);
	_terrain->SetWindSpeed(1.0f);
	_terrain->SetWindTint(Color::White());
	f64 clock = 0.25;
	_desc.time = &clock;
	MaterialAsset* white = Lit("White.mat", Color::White());
	const Vector<u8> engine = Picture();
	const u32 covered = Covered(engine);
	const Vector<u8> still = PictureWith(white);
	EXPECT_LE(Unlike(engine, still, 3), covered / 50);
	EXPECT_TRUE(Picture() == still);
	clock = 0.75;
	const Vector<u8> moved = Picture();
	EXPECT_GT(Unlike(still, moved, 12), covered / 10);
	EXPECT_LE(Unlike(PictureWith(nullptr), moved, 3), covered / 50);
}

TEST_F(TerrainDetailMaterialTest, LargeMeshDrawsWithoutAMaterial) {
	if (!Ready()) {
		GTEST_SKIP() << NO_DEVICE;
	}
	PaintSquare();
	AddGrass(White(), 0.5f);
	UseMesh(PrimitiveShape::Sphere, 0.8f);
	Kind().healthyColor = Kind().dryColor = Color(1.0f, 0.02f, 0.02f);
	ASSERT_NE(Kind().mesh.Get(), nullptr);
	ASSERT_GT(Kind().mesh->submeshes[0].indexCount, TerrainImpl::MAX_PULLED_INDICES);
	ASSERT_TRUE(Open(Shape::Level, Eye, 60.0f));
	EXPECT_GT(Count(Picture(), Reddish), 300u);
	EXPECT_TRUE(Ships(TerrainImpl::DefaultMaterial));
	EXPECT_TRUE(Ships(TerrainImpl::DetailDrawsKernel));
	EXPECT_FALSE(Ships(TerrainImpl::MeshDetailMaterial));
}

TEST_F(TerrainDetailMaterialTest, ProjectShaderDrawsDetails) {
	if (!Ready() || !CompilerAvailable()) {
		GTEST_SKIP() << "no Vulkan device, engine shaders or shader compiler";
	}
	for (const char* name : {"FlatGrass.hlsl", "FlatRock.hlsl"}) {
		std::ifstream file(Checkout::Find((str("Source/Tests/Fixtures/Terrain/") + name).c_str()), std::ios::binary);
		std::stringstream text;
		text << file.rdbuf();
		WriteProjectFile(name, text.str());
	}
	Asset* grassShader = AssetDatabase::LoadAsset(Path("project://FlatGrass.hlsl"));
	Asset* rockShader = AssetDatabase::LoadAsset(Path("project://FlatRock.hlsl"));
	ASSERT_NE(grassShader, nullptr);
	ASSERT_NE(rockShader, nullptr);
	MaterialAsset* grass = LoadMaterial("FlatGrass.mat", grassShader->assetId, "\t\"colors\": { \"flatColor\": [0, 0, 1, 1] }");
	MaterialAsset* rock = LoadMaterial("FlatRock.mat", rockShader->assetId, {});
	PaintSquare();
	AddGrass(White(), 3.0f);
	ASSERT_TRUE(Open(Shape::Level, Eye, 60.0f));
	const u32 green = CountGreen(Picture());
	ASSERT_GT(green, 300u);
	const Vector<u8> blue = PictureWith(grass);
	EXPECT_EQ(Count(blue, Bluish), green);
	EXPECT_EQ(CountGreen(blue), 0u);

	EXPECT_GT(Covered(PictureWith(rock)), 100u);
	UseMesh(PrimitiveShape::Cube, 0.8f);
	ASSERT_TRUE(SettleDetails(_view, _desc));
	const Vector<u8> sides = Picture();
	EXPECT_GT(Count(sides, Reddish), 50u);
	EXPECT_GT(CountGreen(sides), 50u);
}

TEST_F(TerrainDetailMaterialTest, KindTextureReachesTheSurface) {
	if (!Ready() || !CompilerAvailable()) {
		GTEST_SKIP() << "no Vulkan device, engine shaders or shader compiler";
	}
	WriteProjectFile("Textured.hlsl", TEXTURED_SURFACE);
	Asset* shader = AssetDatabase::LoadAsset(Path("project://Textured.hlsl"));
	ASSERT_NE(shader, nullptr);
	MaterialAsset* material = LoadMaterial("Textured.mat", shader->assetId, {});
	ASSERT_NE(material, nullptr);
	PaintSquare();
	AddGrass(Tinted("Red.tga", {255, 0, 0, 255}), 3.0f);
	ASSERT_TRUE(Open(Shape::Level, Eye, 60.0f));
	const Vector<u8> pixels = PictureWith(material);
	const u32 red = Count(pixels, Reddish);
	EXPECT_GT(red, 300u);
	EXPECT_EQ(red, Covered(pixels));
	Kind().texture = Handle<TextureAsset>(Tinted("Blue.tga", {0, 0, 255, 255}));
	EXPECT_EQ(Count(Picture(), Bluish), red);
}

TEST_F(TerrainDetailMaterialTest, CookShipsWhatEachKindDraws) {
	if (!Ready()) {
		GTEST_SKIP() << NO_DEVICE;
	}
	AddGrass(White(), 3.0f);
	AddGrass(White(), 3.0f);
	UseMesh(PrimitiveShape::Cube, 1.0f);
	EXPECT_TRUE(Ships(TerrainImpl::GrassDetailMaterial));
	EXPECT_TRUE(Ships(TerrainImpl::MeshDetailMaterial));
	EXPECT_FALSE(Ships(TerrainImpl::DetailDrawsKernel));

	MaterialAsset* lit = Lit("Rock.mat", Color::White());
	ASSERT_NE(lit, nullptr);
	Kind().material = Handle<MaterialAsset>(lit);
	EXPECT_TRUE(Ships(lit->assetId));
	EXPECT_TRUE(Ships(TerrainImpl::DetailDrawsKernel));
	EXPECT_TRUE(Ships(TerrainImpl::GrassDetailMaterial));
	EXPECT_FALSE(Ships(TerrainImpl::MeshDetailMaterial));

	auto* sky = static_cast<MaterialAsset*>(AssetDatabase::LoadAsset(Path("engine://Materials/DefaultSky.mat")));
	ASSERT_NE(sky, nullptr);
	Kind().material = Handle<MaterialAsset>(sky);
	EXPECT_FALSE(Ships(sky->assetId));
	EXPECT_FALSE(Ships(TerrainImpl::DetailDrawsKernel));
	EXPECT_TRUE(Ships(TerrainImpl::MeshDetailMaterial));

	auto* compact = static_cast<MaterialAsset*>(AssetDatabase::LoadAsset(Path("engine://Materials/TerrainDetail.mat")));
	ASSERT_NE(compact, nullptr);
	_asset->details.erase(_asset->details.begin() + 1);
	Kind().material = Handle<MaterialAsset>(compact);
	EXPECT_TRUE(Ships(TerrainImpl::GrassDetailMaterial));
	EXPECT_FALSE(Ships(TerrainImpl::MeshDetailMaterial));
	EXPECT_FALSE(Ships(TerrainImpl::DetailDrawsKernel));
}

TEST_F(TerrainDetailMaterialTest, UnusableMaterialDrawsTheEngineLook) {
	Listen();
	if (!Ready()) {
		GTEST_SKIP() << NO_DEVICE;
	}
	PaintSquare();
	AddGrass(White(), 3.0f);
	ASSERT_TRUE(Open(Shape::Level, Eye, 60.0f));
	const Vector<u8> engine = Picture();
	auto* ground = static_cast<MaterialAsset*>(AssetDatabase::LoadAsset(Path("engine://Materials/Terrain.mat")));
	ASSERT_NE(ground, nullptr);
	EXPECT_TRUE(PictureWith(ground) == engine);
	EXPECT_EQ(_log->Delivered().Count("can't draw terrain details"), 1u);
	Kind().material = {};
	EXPECT_TRUE(Picture() == engine);
	EXPECT_EQ(_log->Delivered().Count("can't draw terrain details"), 1u);
}

#endif
