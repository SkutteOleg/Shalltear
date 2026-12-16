#include "Shalltear/Core/Asset/AssetDatabase.h"
#include "Shalltear/Core/Asset/PakFormat.h"
#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Graphics/TextureAsset.h"
#include "Shalltear/Core/Graphics/TextureCodecs.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Terrain/TerrainLayer.h"

#include "Layers/LayerPack.h"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>

namespace Shalltear {

	using namespace TerrainImpl;

	namespace {

		constexpr u16 LAYER_RECORD_VERSION = 2;
		constexpr u8 ALL_KINDS = (1u << static_cast<u32>(LayerKind::Count)) - 1u;
		constexpr char PACK_MAGIC[4] = {'S', 'L', 'T', 'L'};
		constexpr u32 PACK_HEADER_BYTES = 72;

		u64 Mix(u64 hash, u64 value) {
			hash ^= value + 0x9E3779B97F4A7C15ull + (hash << 6) + (hash >> 2);
			hash *= 0xBF58476D1CE4E5B9ull;
			return hash ^ (hash >> 31);
		}

		u64 HashBytes(const u8* data, size_t size) {
			u64 hash = 0xCBF29CE484222325ull ^ size;
			size_t at = 0;
			for (; at + 8 <= size; at += 8) {
				u64 word = 0;
				std::memcpy(&word, data + at, 8);
				hash = (hash ^ word) * 0x100000001B3ull;
				hash ^= hash >> 29;
			}
			for (; at < size; ++at) {
				hash = (hash ^ data[at]) * 0x100000001B3ull;
			}
			return Mix(hash, size);
		}

		u64 Bits(f32 value) {
			u32 bits = 0;
			std::memcpy(&bits, &value, sizeof(bits));
			return bits;
		}

		TextureFamily FamilyOf(RHI::Format format) {
			return RHI::IsASTC(format) ? TextureFamily::Mobile : TextureFamily::Desktop;
		}

		u64 PackKey(const LayerInputs& inputs, const LayerFormats& formats, u32 side) {
			u64 key = Mix(0x6C61796572ull, LAYER_RECORD_VERSION);
			key = Mix(key, side);
			for (const RHI::Format format : formats.kinds) {
				key = Mix(key, static_cast<u64>(format));
			}
			key = Mix(key, Bits(inputs.metallic));
			key = Mix(key, Bits(inputs.smoothness));
			for (const LayerSource& source : inputs.kinds) {
				key = Mix(key, source.present ? 1u : 0u);
				if (source.present) {
					key = Mix(key, static_cast<u64>(source.format));
					key = Mix(key, (static_cast<u64>(static_cast<u32>(source.size.x)) << 32) | static_cast<u32>(source.size.y));
					key = Mix(key, source.mips);
					key = Mix(key, HashBytes(source.pixels.data(), source.pixels.size()));
				}
			}
			return key;
		}

		std::filesystem::path NativePath(const Path& path) {
			const str& text = path.ToString();
			return std::filesystem::path(std::u8string_view(reinterpret_cast<const char8_t*>(text.data()), text.size()));
		}

		Path PackCachePath(const Guid& layer, TextureFamily family) {
			const Path resolved = FileSystem::Resolve(Path(std::format("project://Library/Terrain/Layers/{}.{}.slterrainlayerpack", layer.ToString(),
																	   family == TextureFamily::Mobile ? "Mobile" : "Desktop")));
			return resolved.ToString().find("://") == str::npos ? resolved : Path();
		}

		struct PackHeader {
			char magic[4] = {};
			u16 version = 0;
			u16 unused = 0;
			u64 key = 0;
			u32 side = 0;
			u32 mips = 0;
			u8 formats[3] = {};
			u8 missing = 0;
			f32 average[4] = {};
			u32 unused3 = 0;
			u64 sizes[3] = {};
		};
		static_assert(sizeof(PackHeader) == PACK_HEADER_BYTES);

		bool ReadPackCache(const Path& file, u64 key, LayerPack& out) {
			FileReader reader;
			PackHeader header;
			if (file.ToString().empty() || !reader.Open(file, FileSharing::ReadDelete) || reader.GetSize() < PACK_HEADER_BYTES ||
				!reader.ReadAt(0, std::span<u8>(reinterpret_cast<u8*>(&header), sizeof(header))) || std::memcmp(header.magic, PACK_MAGIC, 4) != 0 ||
				header.version != LAYER_RECORD_VERSION || header.key != key || (header.missing & ~ALL_KINDS) != 0 ||
				reader.GetSize() != PACK_HEADER_BYTES + header.sizes[0] + header.sizes[1] + header.sizes[2]) {
				return false;
			}
			out.side = header.side;
			out.mips = header.mips;
			out.average = Vec4(header.average[0], header.average[1], header.average[2], header.average[3]);
			out.missing = header.missing;
			u64 at = PACK_HEADER_BYTES;
			for (u32 kind = 0; kind < 3; ++kind) {
				out.formats.kinds[kind] = static_cast<RHI::Format>(header.formats[kind]);
				out.kinds[kind].resize(static_cast<size_t>(header.sizes[kind]));
				if (!reader.ReadAt(at, out.kinds[kind])) {
					return false;
				}
				at += header.sizes[kind];
			}
			return true;
		}

		void WritePackCache(const Path& file, u64 key, const LayerPack& pack) {
			if (file.ToString().empty()) {
				return;
			}
			PackHeader header;
			std::memcpy(header.magic, PACK_MAGIC, 4);
			header.version = LAYER_RECORD_VERSION;
			header.key = key;
			header.side = pack.side;
			header.mips = pack.mips;
			header.average[0] = pack.average.x;
			header.average[1] = pack.average.y;
			header.average[2] = pack.average.z;
			header.average[3] = pack.average.w;
			header.missing = pack.missing;
			for (u32 kind = 0; kind < 3; ++kind) {
				header.formats[kind] = static_cast<u8>(pack.formats.kinds[kind]);
				header.sizes[kind] = pack.kinds[kind].size();
			}
			std::error_code ec;
			std::filesystem::create_directories(NativePath(file).parent_path(), ec);
			const Path temporary(file.ToString() + ".tmp");
			{
				std::ofstream stream(NativePath(temporary), std::ios::binary | std::ios::trunc);
				stream.write(reinterpret_cast<const char*>(&header), sizeof(header));
				for (const Vector<u8>& bytes : pack.kinds) {
					stream.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
				}
				if (!stream) {
					std::filesystem::remove(NativePath(temporary), ec);
					return;
				}
			}
			std::filesystem::rename(NativePath(temporary), NativePath(file), ec);
			if (ec) {
				std::filesystem::remove(NativePath(temporary), ec);
			}
		}

		bool Encodable(const LayerFormats& formats) {
			for (const RHI::Format format : formats.kinds) {
				if (RHI::IsBlockCompressed(format)) {
					const TextureCodec* codec = TextureCodecs::Find(format);
					if (!codec || !codec->encode) {
						return false;
					}
				}
			}
			return true;
		}

		// imports for family go in owned, caller should Delete them
		void TexturesFor(const TerrainLayer& layer, TextureFamily family, const TextureAsset* out[3], Asset* owned[3]) {
			const TextureAsset* loaded[3] = {layer.color.Get(), layer.normal.Get(), layer.mask.Get()};
			for (u32 kind = 0; kind < 3; ++kind) {
				out[kind] = loaded[kind];
				owned[kind] = nullptr;
				if (!loaded[kind] || !RHI::IsBlockCompressed(loaded[kind]->format) || FamilyOf(loaded[kind]->format) == family) {
					continue;
				}
				Asset* imported = AssetDatabase::ImportForTextureFamily(loaded[kind]->assetId, family);
				if (!imported || imported->GetAssetTypeId() != loaded[kind]->GetAssetTypeId()) {
					if (imported) {
						Delete(imported);
					}
					continue;
				}
				owned[kind] = imported;
				out[kind] = static_cast<const TextureAsset*>(imported);
			}
		}

	} // anonymous namespace

	bool TerrainLayer::Cook(CookWriter& descriptor, CookWriter& payload) const {
		const TextureFamily family = descriptor.GetTextureFamily();
		const bool mobile = family == TextureFamily::Mobile;
		LayerFormats formats = mobile ? MobileLayerFormats() : DesktopLayerFormats();
		if (!Encodable(formats)) {
			formats = PlainLayerFormats();
		}
		const u32 side = LayerSideFor(mobile);

		LayerInputs inputs;
		GatherLayerInputs(*this, inputs);
		const u64 key = PackKey(inputs, formats, side);
		const Path cache = PackCachePath(assetId, family);
		LayerPack pack;
		if (!ReadPackCache(cache, key, pack)) {
			const TextureAsset* textures[3] = {};
			Asset* owned[3] = {};
			TexturesFor(*this, family, textures, owned);
			LayerInputs familyInputs;
			GatherTextureInputs(textures, metallic, smoothness, familyInputs);
			str error;
			const bool built = BuildLayerPack(familyInputs, side, formats, pack, error);
			for (Asset* asset : owned) {
				if (asset) {
					Delete(asset);
				}
			}
			if (!built) {
				SLT_LOG_ERROR("Terrain", "layer '{}' can't be cooked: {}", virtualPath, error);
				return false;
			}
			WritePackCache(cache, key, pack);
		}

		descriptor.SetReferencesNotedOnly(true);
		descriptor.Write(LAYER_RECORD_VERSION);
		descriptor.Write(tint.r);
		descriptor.Write(tint.g);
		descriptor.Write(tint.b);
		descriptor.Write(tint.a);
		descriptor.Write(normalScale);
		descriptor.Write(metallic);
		descriptor.Write(smoothness);
		descriptor.Write(size.x);
		descriptor.Write(size.y);
		descriptor.Write(offset.x);
		descriptor.Write(offset.y);
		descriptor.Write(static_cast<u8>(triplanar ? 1 : 0));
		descriptor.Write(heightBias);
		descriptor.WriteString(surface);
		descriptor.Write(pack.side);
		descriptor.Write(pack.mips);
		for (const RHI::Format format : pack.formats.kinds) {
			descriptor.Write(static_cast<u8>(format));
		}
		descriptor.Write(pack.average.x);
		descriptor.Write(pack.average.y);
		descriptor.Write(pack.average.z);
		descriptor.Write(pack.average.w);
		descriptor.Write(pack.missing);
		for (const Vector<u8>& bytes : pack.kinds) {
			descriptor.Write(static_cast<u64>(bytes.size()));
			payload.WriteBytes(bytes.data(), bytes.size());
		}
		return true;
	}

	bool TerrainLayer::LoadCooked(CookReader& descriptor, CookReader& payload) {
		u16 version = 0;
		u8 projected = 0;
		descriptor.Read(version);
		descriptor.Read(tint.r);
		descriptor.Read(tint.g);
		descriptor.Read(tint.b);
		descriptor.Read(tint.a);
		descriptor.Read(normalScale);
		descriptor.Read(metallic);
		descriptor.Read(smoothness);
		descriptor.Read(size.x);
		descriptor.Read(size.y);
		descriptor.Read(offset.x);
		descriptor.Read(offset.y);
		descriptor.Read(projected);
		descriptor.Read(heightBias);
		surface = str(descriptor.ReadString());
		triplanar = projected != 0;

		auto pack = std::make_shared<LayerPack>();
		u8 formats[3] = {};
		descriptor.Read(pack->side);
		descriptor.Read(pack->mips);
		for (u8& format : formats) {
			descriptor.Read(format);
		}
		descriptor.Read(pack->average.x);
		descriptor.Read(pack->average.y);
		descriptor.Read(pack->average.z);
		descriptor.Read(pack->average.w);
		descriptor.Read(pack->missing);
		for (u32 kind = 0; kind < 3; ++kind) {
			pack->formats.kinds[kind] = static_cast<RHI::Format>(formats[kind]);
		}
		const bool known = pack->formats == DesktopLayerFormats() || pack->formats == MobileLayerFormats() || pack->formats == PlainLayerFormats();
		if (descriptor.Failed() || version != LAYER_RECORD_VERSION || !known || pack->side == 0 || pack->side > 4096 ||
			pack->mips != LayerMipCount(pack->side) || (pack->missing & ~ALL_KINDS) != 0) {
			return false;
		}
		for (u32 kind = 0; kind < 3; ++kind) {
			u64 bytes = 0;
			if (!descriptor.Read(bytes) || bytes != LayerMipOffset(pack->formats.kinds[kind], pack->side, pack->mips) ||
				!payload.ReadInto(pack->kinds[kind], bytes)) {
				return false;
			}
		}
		color = {};
		normal = {};
		mask = {};
		_cooked = std::move(pack);
		return true;
	}

	bool TerrainLayer::CookImportState(CookWriter& importState) const {
		(void)importState;
		return false;
	}

} // namespace Shalltear
