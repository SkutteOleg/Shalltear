#include "Brushes/TerrainBrush.h"

#include "Shalltear/Core/Asset/AssetDatabase.h"
#include "Shalltear/Core/Graphics/TextureCodecs.h"
#include "Shalltear/Core/Reflection/TypeRegistry.h"
#include "Shalltear/Editor/EditorIcons.h"
#include "Shalltear/Editor/EditorPreviews.h"
#include "Shalltear/Editor/EditorTheme.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <numbers>

namespace Shalltear::TerrainEditor {

	namespace {

		constexpr u32 PREVIEW_RADIUS = 31;

		u64 Mix(u64 hash, u64 value) {
			hash ^= value + 0x9E3779B97F4A7C15ull + (hash << 6) + (hash >> 2);
			return hash * 0xBF58476D1CE4E5B9ull;
		}

		u64 MixFloat(u64 hash, f32 value) {
			return Mix(hash, std::bit_cast<u32>(value));
		}

		bool ReadRed(const TextureAsset& texture, Vector<u8>& out, u32& outSide) {
			const u32 width = static_cast<u32>(std::max(texture.size.x, 0));
			const u32 height = static_cast<u32>(std::max(texture.size.y, 0));
			if (width == 0 || height == 0 || texture.pixels.empty()) {
				return false;
			}
			Vector<u8> decoded{GetMemoryResource(MemTag::Editor)};
			const u8* texels = texture.pixels.data();
			u32 stride = 0;
			u32 red = 0;
			switch (texture.format) {
			case RHI::Format::R8Unorm:
				stride = 1;
				break;
			case RHI::Format::RGBA8Unorm:
			case RHI::Format::RGBA8SRGB:
				stride = 4;
				break;
			case RHI::Format::BGRA8Unorm:
			case RHI::Format::BGRA8SRGB:
				stride = 4;
				red = 2;
				break;
			default: {
				const TextureCodec* codec = TextureCodecs::Find(texture.format);
				const RHI::Format into = TextureCodecs::DecodedFormat(texture.format);
				if (!codec || !codec->decode || (into != RHI::Format::RGBA8Unorm && into != RHI::Format::RGBA8SRGB)) {
					return false;
				}
				decoded.resize(static_cast<size_t>(width) * height * 4);
				if (!codec->decode(texture.format, texture.pixels, texture.size, decoded)) {
					return false;
				}
				texels = decoded.data();
				stride = 4;
				break;
			}
			}
			if (texture.pixels.size() < static_cast<size_t>(width) * height * stride && decoded.empty()) {
				return false;
			}
			const u32 side = std::max(width, height);
			out.resize(static_cast<size_t>(side) * side);
			for (u32 z = 0; z < side; ++z) {
				const u32 fromZ = std::min(z * height / side, height - 1);
				for (u32 x = 0; x < side; ++x) {
					const u32 fromX = std::min(x * width / side, width - 1);
					out[static_cast<size_t>(z) * side + x] = texels[(static_cast<size_t>(fromZ) * width + fromX) * stride + red];
				}
			}
			outSide = side;
			return true;
		}

		bool ProduceBrush(const AssetPreviewRequest& request, AssetPreviewImage& out) {
			Asset* asset = request.asset ? request.asset : AssetDatabase::LoadAssetByGuid(request.guid);
			if (!asset || !TypeRegistry::IsDerivedFrom(asset->GetType(), TerrainBrush::GetReflectType())) {
				return false;
			}
			const TerrainBrush* brush = static_cast<const TerrainBrush*>(asset);
			LoadedBrush loaded;
			LoadBrush(brush, loaded);
			TerrainTools::Footprint print;
			TerrainTools::MakeFootprint(loaded.stroke.shape, static_cast<f32>(PREVIEW_RADIUS), loaded.stroke.rotation, print);
			const Color32 ink = EditorTheme::GetColor32(EditorTheme::ColorToken::Text);
			out.decodedPixels.assign(static_cast<size_t>(print.width) * print.height * 4, u8{0});
			for (u32 at = 0; at < print.width * print.height; ++at) {
				const f32 value = std::clamp(print.values[at], 0.0f, 1.0f);
				u8* texel = out.decodedPixels.data() + static_cast<size_t>(at) * 4;
				texel[0] = ink.r;
				texel[1] = ink.g;
				texel[2] = ink.b;
				texel[3] = static_cast<u8>(value * 255.0f + 0.5f);
			}
			out.pixels = {out.decodedPixels.data(), out.decodedPixels.size()};
			out.pixelsFormat = RHI::Format::RGBA8SRGB;
			out.size = Vec2I(static_cast<i32>(print.width), static_cast<i32>(print.height));
			if (brush->mask.IsValid()) {
				out.dependencies.push_back(brush->mask->assetId);
			}
			return true;
		}

	} // anonymous namespace

	void LoadBrush(const TerrainBrush* brush, LoadedBrush& out) {
		out.mask.clear();
		out.maskSide = 0;
		out.asset = brush ? brush->assetId : Guid{};
		out.stroke = TerrainTools::StrokeBrush{};
		u64 identity = 0x6272757368ull;
		if (brush) {
			out.falloff = brush->falloff;
			const TextureAsset* mask = brush->mask.Get();
			if (mask && ReadRed(*mask, out.mask, out.maskSide)) {
				identity = Mix(identity, mask->assetId.high ^ (mask->assetId.low << 1));
				identity = Mix(identity, mask->version);
			}
			out.stroke.shape.radiusScale = brush->radiusScale;
			out.stroke.shape.remapMin = brush->remapMin;
			out.stroke.shape.remapMax = brush->remapMax;
			out.stroke.shape.invert = brush->invert;
			out.stroke.spacing = std::max(brush->spacing, 0.01f);
			out.stroke.rotation = brush->rotation * std::numbers::pi_v<f32> / 180.0f;
			out.stroke.randomRotation = brush->randomRotation;
			out.stroke.followPath = brush->followPath;
		} else {
			out.falloff = AnimationCurve{{Keyframe{.time = 0.0f, .value = 1.0f}, Keyframe{.time = 1.0f, .value = 0.0f}}, GetMemoryResource(MemTag::Editor)};
		}
		for (const Keyframe& key : out.falloff.keys) {
			identity = MixFloat(MixFloat(MixFloat(MixFloat(identity, key.time), key.value), key.inTangent), key.outTangent);
		}
		identity = MixFloat(MixFloat(MixFloat(identity, out.stroke.shape.radiusScale), out.stroke.shape.remapMin), out.stroke.shape.remapMax);
		identity = Mix(identity, out.stroke.shape.invert ? 1u : 0u);
		out.stroke.shape.mask = std::span<const u8>(out.mask.data(), out.mask.size());
		out.stroke.shape.maskSide = out.maskSide;
		out.stroke.shape.falloff = &out.falloff;
		out.stroke.shape.identity = identity == 0 ? 1 : identity;
	}

	void RegisterBrushes(const void* owner) {
		EditorPreviews::AssetBadges::Register(TerrainBrush::GetReflectType()->name, EditorIcons::Glyph::AssetTerrainBrush,
											  EditorTheme::ColorToken::AssetMaterial, owner);
		EditorPreviews::RegisterProducer(TerrainBrush::GetReflectType()->name, &ProduceBrush, owner);
	}

} // namespace Shalltear::TerrainEditor
