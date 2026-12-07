#pragma once

#include "Shalltear/Core/Types.h"

#include <atomic>
#include <span>

namespace Shalltear::Web {

	// must match ShalltearPage.js's constants
	enum class RecordKind : u32 {
		None = 0,
		Visibility = 1,
		Focus = 2,
		PointerMove = 3,
		// values: width/height in device px, axes[0]: devicePixelRatio
		Size = 4,
		// values[0]: hertz, snapped to a common rate
		Refresh = 5,
		// values[0]: 1 while the canvas's container is the fullscreen element
		Fullscreen = 6,
		// values[0]: 1 while the pointer is locked to the canvas
		PointerLock = 7,
		// values: left, top, right, bottom in device px
		Insets = 8,
		// values[0]: PageRequest left pending until a key press/click
		Refused = 9,
	};

	// must match ShalltearPage.js's constants
	enum class PageRequest : i32 {
		EnterFullscreen = 1,
		ExitFullscreen = 2,
		LockPointer = 3,
		UnlockPointer = 4,
		WriteClipboard = 5,
		OpenURL = 6,
	};

	// must match ShalltearPage.js's constants
	enum class VisibilityCause : i32 {
		VisibilityChange = 0,
		PageTransition = 1,
	};

	inline constexpr u32 RING_LAYOUT_VERSION = 1;
	inline constexpr u32 RING_CAPACITY = 4096;
	inline constexpr size_t RECORD_VALUES = 6;

	// 64 bytes, read by ShalltearPage.js at fixed offsets
	struct Record {
		RecordKind kind = RecordKind::None;
		u32 flags = 0;
		i32 values[RECORD_VALUES] = {};
		f32 axes[RECORD_VALUES] = {};
		// milliseconds since 1970 (performance.timeOrigin + timeStamp)
		f64 time = 0.0;
	};
	static_assert(sizeof(Record) == 64);

	// 1 writer (page thread), 1 reader (game thread), counters wrap
	struct Ring {
		std::atomic<u32> written{0};
		std::atomic<u32> read{0};
		std::atomic<u32> dropped{0};
		u32 reserved = 0;
		Record records[RING_CAPACITY];

		bool Post(const Record& record);
		size_t Drain(std::span<Record> out);
		bool Wait(f64 timeoutSeconds);
		// newest unread record of a kind, left in ring
		bool FindLatest(RecordKind kind, Record& out) const;
	};
	static_assert(RING_CAPACITY > 0 && (RING_CAPACITY & (RING_CAPACITY - 1)) == 0);

	struct RingLayout {
		u32 version = 0;
		u32 recordBytes = 0;
		u32 capacity = 0;
		u32 address = 0;
	};

	Ring& GetRing();

} // namespace Shalltear::Web
