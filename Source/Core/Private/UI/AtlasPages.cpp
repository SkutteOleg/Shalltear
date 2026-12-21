#include "UI/AtlasPages.h"

#include <algorithm>
#include <utility>

namespace Shalltear::UI {

	namespace {

		constexpr i32 PAGE_MARGIN = 1;

		bool SlotFits(Vec2I slot, Vec2I page) {
			return slot.x + PAGE_MARGIN <= page.x && slot.y + PAGE_MARGIN <= page.y;
		}

	} // anonymous namespace

	AtlasPages::AtlasPages(const CreateInfo& createInfo)
		: _config(createInfo) {
		_config.size = {std::max(64, _config.size.x), std::max(64, _config.size.y)};
		_config.maxSize = std::max({_config.maxSize, _config.size.x, _config.size.y});
	}

	Vec2I AtlasPages::SlotOf(Vec2I size) const {
		return {size.x + _config.padding * 2, size.y + _config.padding * 2};
	}

	Vec2I AtlasPages::Doubled(Vec2I size) const {
		return {std::min(size.x * 2, _config.maxSize), std::min(size.y * 2, _config.maxSize)};
	}

	bool AtlasPages::CanFit(Vec2I size) const {
		return SlotFits(SlotOf(size), {_config.maxSize, _config.maxSize});
	}

	bool AtlasPages::BeginFrame() {
		++_frame;
		_refused = false;
		for (RHI::TextureHandle texture : _retired) {
			_config.backend->DestroyAtlas(texture);
		}
		_retired.clear();
		for (size_t i = 0; i + 1 < _pages.size();) {
			if (_pages[i].used + 1 < _frame) {
				_config.backend->DestroyAtlas(_pages[i].texture);
				_pages.erase(_pages.begin() + static_cast<std::ptrdiff_t>(i));
			} else {
				++i;
			}
		}
		return std::exchange(_overflowed, false);
	}

	void AtlasPages::Reset() {
		for (const Page& page : _pages) {
			_retired.push_back(page.texture);
		}
		_pages.clear();
	}

	bool AtlasPages::Touch(RHI::TextureHandle page) {
		if (!page.IsValid()) {
			return false;
		}
		for (Page& live : _pages) {
			if (live.texture == page) {
				live.used = _frame;
				return true;
			}
		}
		return false;
	}

	bool AtlasPages::Describe(AtlasPage& out) const {
		if (_pages.empty()) {
			return false;
		}
		const Page& page = _pages.back();
		out.texture = page.texture;
		out.size = page.size;
		out.format = _config.format;
		out.entries = page.entries;
		out.full = _full;
		out.livePages = static_cast<u32>(_pages.size());
		return true;
	}

	u32 AtlasPages::LiveBytes() const {
		u32 bytes = 0;
		for (const Page& page : _pages) {
			bytes += static_cast<u32>(page.size.x) * static_cast<u32>(page.size.y) * AtlasBytesPerTexel(_config.format);
		}
		return bytes;
	}

	bool AtlasPages::CreatePage(Vec2I size) {
		const RHI::TextureHandle texture = _refused ? RHI::TextureHandle{} : _config.backend->CreateAtlas(size, _config.format);
		if (!texture.IsValid()) {
			_refused = true;
			return false;
		}
		if (!_pages.empty()) {
			_pages.back().used = _frame;
		}
		if (_pages.size() == MAX_PAGES) {
			_retired.push_back(_pages.front().texture);
			_pages.erase(_pages.begin());
		}
		_pages.push_back({texture, size, _frame, _frame, 0});
		_x = PAGE_MARGIN;
		_y = PAGE_MARGIN;
		_shelfHeight = 0;
		_full = false;
		return true;
	}

	bool AtlasPages::OpenPage(Vec2I largest, bool again) {
		if (_pages.empty()) {
			return false;
		}
		const Page& newest = _pages.back();
		const Vec2I slot = SlotOf(largest);
		Vec2I size = OpenedLately(newest) ? Doubled(newest.size) : _config.size;
		while (!SlotFits(slot, size) && Doubled(size) != size) {
			size = Doubled(size);
		}
		if (again && newest.size == size) {
			return false;
		}
		if (_pages.size() == MAX_PAGES && _pages.front().opened == _frame) {
			_overflowed = true;
			return false;
		}
		return CreatePage(size);
	}

	bool AtlasPages::Add(Vec2I size, std::span<const u8> pixels, Rect& outUV) {
		if (_pages.empty() && !CreatePage(_config.size)) {
			return false;
		}
		Page& page = _pages.back();
		const Vec2I slot = SlotOf(size);
		const bool closed = page.size != _config.size && !OpenedLately(page);
		if (_full || closed || !SlotFits(slot, page.size)) {
			return false;
		}
		if (_x + slot.x > page.size.x) {
			_x = PAGE_MARGIN;
			_y += _shelfHeight + PAGE_MARGIN;
			_shelfHeight = 0;
		}
		if (_y + slot.y > page.size.y) {
			_full = true;
			return false;
		}

		const size_t texel = AtlasBytesPerTexel(_config.format);
		const size_t rowBytes = static_cast<size_t>(size.x) * texel;
		const size_t slotRowBytes = static_cast<size_t>(slot.x) * texel;
		_slotPixels.assign(slotRowBytes * static_cast<size_t>(slot.y), 0);
		for (i32 y = 0; y < size.y; ++y) {
			const u8* source = pixels.data() + static_cast<size_t>(y) * rowBytes;
			std::copy(source, source + rowBytes,
					  _slotPixels.data() + static_cast<size_t>(y + _config.padding) * slotRowBytes + static_cast<size_t>(_config.padding) * texel);
		}
		_config.backend->UpdateAtlas(page.texture, RectI{_x, _y, slot.x, slot.y}, {_slotPixels.data(), _slotPixels.size()});

		const f32 invW = 1.0f / static_cast<f32>(page.size.x);
		const f32 invH = 1.0f / static_cast<f32>(page.size.y);
		outUV = {static_cast<f32>(_x + _config.padding) * invW, static_cast<f32>(_y + _config.padding) * invH,
				 static_cast<f32>(size.x) * invW, static_cast<f32>(size.y) * invH};
		_x += slot.x;
		_shelfHeight = std::max(_shelfHeight, slot.y);
		++page.entries;
		return true;
	}

} // namespace Shalltear::UI
