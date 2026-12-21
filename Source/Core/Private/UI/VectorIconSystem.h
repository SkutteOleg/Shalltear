#pragma once

#include "UI/AtlasPages.h"
#include "UI/UIInternal.h"
#include "UI/VectorRasterizer.h"

#include "Shalltear/Core/UI/UIAtlas.h"
#include "Shalltear/Core/UI/VectorIcon.h"

#include <algorithm>
#include <cmath>

namespace Shalltear::UI {

	class VectorIconSystem final : public IVectorIconSystem {
	public:
		struct CreateInfo {
			IAtlasBackend* backend = nullptr;
			Vec2I atlasSize = {1024, 1024};
			i32 maxAtlasSize = 4096;
			i32 padding = 2;
			u64 retentionFrames = 120;
		};

		explicit VectorIconSystem(const CreateInfo& createInfo)
			: _config(createInfo),
			  _pages({createInfo.backend, AtlasFormat::RGBA8, createInfo.atlasSize, createInfo.maxAtlasSize, createInfo.padding}) {
			SLT_CORE_ASSERT_MSG(_config.backend != nullptr, "VectorIconSystem requires an atlas backend");
		}
		~VectorIconSystem() override = default;
		VectorIconSystem(const VectorIconSystem&) = delete;
		VectorIconSystem& operator=(const VectorIconSystem&) = delete;

		Vec2 MeasureIcon(Handle<VectorAsset> asset, f32 sizePx) override {
			const VectorAsset* image = asset.Get();
			if (!image || image->IsEmpty()) {
				return {};
			}
			return image->FitInto(std::min(sizePx, MAX_ICON_PX));
		}

		bool GetIcon(const IconQuery& query, RasterizedIcon& out) override {
			out = RasterizedIcon{};
			const VectorAsset* image = query.asset.Get();
			if (!image || image->IsEmpty() || query.sizePx < 1.0f) {
				return false;
			}
			const f32 clamped = std::min(query.sizePx, MAX_ICON_PX);
			const u32 sizePx = static_cast<u32>(std::max<long>(1, std::lround(clamped)));

			const IconKey key{query.asset.GetInstanceId(), sizePx, HashPalette(query.palette)};
			auto it = _entries.find(key);
			if (it == _entries.end()) {
				IconEntry entry;
				if (!_rasterizer.Rasterize(*image, static_cast<f32>(sizePx), query.palette, entry.pixels, entry.size)) {
					return false;
				}
				++_stats.rasterizations;
				it = _entries.emplace(key, std::move(entry)).first;
			}
			IconEntry& entry = it->second;
			entry.lastUsedFrame = _frame;
			if (!_pages.Touch(entry.page) && !Pack(entry)) {
				return false;
			}
			out.atlas = entry.page;
			out.uv = entry.uv;
			out.sizePx = Vec2{static_cast<f32>(entry.size.x), static_cast<f32>(entry.size.y)};
			return true;
		}

		void EndFrame() override {
			++_frame;
			if (_pages.BeginFrame()) {
				_pages.Reset();
			}
		}

		void ResetPages() { _pages.Reset(); }

		[[nodiscard]] Stats GetStats() const override {
			Stats stats = _stats;
			stats.entries = static_cast<u32>(_entries.size());
			stats.atlasBytes = _pages.LiveBytes();
			return stats;
		}

		bool GetAtlasPage(AtlasPage& out) const override { return _pages.Describe(out); }
	private:
		struct IconKey {
			u64 assetId = 0;
			u32 sizePx = 0;
			u64 paletteHash = 0;
			bool operator==(const IconKey&) const = default;
		};
		struct IconKeyHash {
			size_t operator()(const IconKey& key) const {
				u64 hash = key.assetId * 0x9E3779B97F4A7C15ull;
				hash ^= static_cast<u64>(key.sizePx) * 0x100000001B3ull;
				hash ^= key.paletteHash + 0x9E3779B97F4A7C15ull + (hash << 6) + (hash >> 2);
				return static_cast<size_t>(hash);
			}
		};

		struct IconEntry {
			Vector<u8> pixels{GetMemoryResource(MemTag::UI)};
			Vec2I size{};
			Rect uv{};
			RHI::TextureHandle page;
			u64 lastUsedFrame = 0;
		};

		[[nodiscard]] static u64 HashPalette(const IconPalette& palette) {
			u64 hash = 0xCBF29CE484222325ull ^ palette.overrideMask;
			for (u32 slot = 0; slot < MAX_ICON_SLOTS; ++slot) {
				if (!palette.Overrides(slot)) {
					continue;
				}
				const Color32 packed = palette.slots[slot].ToColor32();
				const u64 value = (static_cast<u64>(packed.r) << 24) | (static_cast<u64>(packed.g) << 16) |
								  (static_cast<u64>(packed.b) << 8) | static_cast<u64>(packed.a);
				hash = (hash ^ (value + slot)) * 0x100000001B3ull;
			}
			return hash;
		}

		bool Pack(IconEntry& entry) {
			const std::span<const u8> pixels{entry.pixels.data(), entry.pixels.size()};
			if (!_pages.Add(entry.size, pixels, entry.uv)) {
				if (!_pages.CanFit(entry.size) || !_pages.OpenPage(entry.size, false) || !_pages.Add(entry.size, pixels, entry.uv)) {
					if (_pages.Newest().IsValid() && !_overflowLogged) {
						SLT_LOG_WARN("UI", "icon atlas ({}x{}) can't hold one frame's icons (extra icons won't draw)", _config.maxAtlasSize,
									 _config.maxAtlasSize);
						_overflowLogged = true;
					}
					return false;
				}
				++_stats.pageTurns;
				const u64 cutoff = _frame > _config.retentionFrames ? _frame - _config.retentionFrames : 0;
				std::erase_if(_entries, [cutoff](const auto& item) { return item.second.lastUsedFrame < cutoff; });
			}
			entry.page = _pages.Newest();
			return true;
		}

		CreateInfo _config;
		AtlasPages _pages;
		HashMap<IconKey, IconEntry, IconKeyHash> _entries{GetMemoryResource(MemTag::UI)};
		u64 _frame = 1;
		Stats _stats;
		bool _overflowLogged = false;

		VectorRasterizer _rasterizer;
	};

} // namespace Shalltear::UI
