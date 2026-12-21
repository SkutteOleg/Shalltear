#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/CoreAPI.h"
#include "Shalltear/Core/UI/UIAtlas.h"
#include "Shalltear/Core/UI/UITypes.h"

#include <span>

namespace Shalltear::UI {

	class SHALLTEAR_CORE_API AtlasPages {
	public:
		struct CreateInfo {
			IAtlasBackend* backend = nullptr;
			AtlasFormat format = AtlasFormat::R8;
			Vec2I size = {1024, 1024};
			// larger needs a maxImageDimension2D check
			i32 maxSize = 4096;
			i32 padding = 2;
		};

		explicit AtlasPages(const CreateInfo& createInfo);

		// Reset + add images again when true
		[[nodiscard]] bool BeginFrame();
		void Reset();

		// tightly packed (no row padding)
		bool Add(Vec2I size, std::span<const u8> pixels, Rect& outUV);
		[[nodiscard]] bool CanFit(Vec2I size) const;
		[[nodiscard]] bool IsUnavailable() const { return _refused && _pages.empty(); }

		// again = same images filled newest page
		bool OpenPage(Vec2I largest, bool again);

		bool Touch(RHI::TextureHandle page);

		[[nodiscard]] RHI::TextureHandle Newest() const { return _pages.empty() ? RHI::TextureHandle{} : _pages.back().texture; }
		bool Describe(AtlasPage& out) const;
		[[nodiscard]] u32 LiveBytes() const;
	private:
		struct Page {
			RHI::TextureHandle texture;
			Vec2I size{};
			u32 opened = 0;
			u32 used = 0;
			u32 entries = 0;
		};
		static constexpr size_t MAX_PAGES = 4;

		bool CreatePage(Vec2I size);
		[[nodiscard]] Vec2I SlotOf(Vec2I size) const;
		[[nodiscard]] Vec2I Doubled(Vec2I size) const;
		[[nodiscard]] bool OpenedLately(const Page& page) const { return page.opened + 1 >= _frame; }

		CreateInfo _config;
		Vector<Page> _pages{GetMemoryResource(MemTag::UI)};
		// possibly used by this frame's quads
		Vector<RHI::TextureHandle> _retired{GetMemoryResource(MemTag::UI)};
		Vector<u8> _slotPixels{GetMemoryResource(MemTag::UI)};
		u32 _frame = 0;
		i32 _x = 0;
		i32 _y = 0;
		i32 _shelfHeight = 0;
		bool _full = false;
		bool _refused = false;
		bool _overflowed = false;
	};

} // namespace Shalltear::UI
