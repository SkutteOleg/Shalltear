#pragma once

#include "AudioVoiceInternals.h"
#include "Platform/FloatEnvironment.h"

#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Platform.h"
#include "Shalltear/Core/Time.h"
#include "Shalltear/Core/Types.h"

#include <span>
#include <thread>

struct OpusMSDecoder;

namespace Shalltear {

	namespace AudioImpl {

		namespace Realtime {

			inline u64 GetTicks() [[clang::nonblocking]] {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wfunction-effects"
				return Time::GetTicks();
#pragma clang diagnostic pop
			}

			inline std::thread::id GetThreadId() [[clang::nonblocking]] {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wfunction-effects"
				return std::this_thread::get_id();
#pragma clang diagnostic pop
			}

			struct DenormalsFlushed {
				DenormalsFlushed() [[clang::nonblocking]] : _saved(FloatEnvironment::FlushDenormals()) {}
				~DenormalsFlushed() [[clang::nonblocking]] { FloatEnvironment::Restore(_saved); }
				DenormalsFlushed(const DenormalsFlushed&) = delete;
				DenormalsFlushed& operator=(const DenormalsFlushed&) = delete;
			private:
				u32 _saved = 0;
			};

			inline bool ReadAt(const FileReader& file, u64 offset, std::span<u8> out) [[clang::nonallocating]] {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wfunction-effects"
				return file.ReadAt(offset, out);
#pragma clang diagnostic pop
			}

			i32 OpusDecode(OpusMSDecoder* decoder, const u8* packet, u32 size, f32* out, u32 frames) [[clang::nonallocating]];

			bool OpusInit(OpusMSDecoder* decoder, u32 channels, u8 streams, u8 coupled, const u8* mapping) [[clang::nonallocating]];

		} // namespace Realtime

	} // namespace AudioImpl

} // namespace Shalltear
