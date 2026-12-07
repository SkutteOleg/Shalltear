#include <cstddef>
#include <cstdint>

extern "C" {

int getentropy(void* buffer, size_t length);
uintptr_t emscripten_stack_get_base(void);
uintptr_t emscripten_stack_get_end(void);

int32_t SystemJS_RandomBytes(uint8_t* buffer, int32_t length) {
	if (!buffer || length <= 0) {
		return 0;
	}
	int32_t offset = 0;
	while (offset < length) {
		const size_t remaining = static_cast<size_t>(length - offset);
		const size_t chunk = remaining > 256 ? 256 : remaining;
		if (getentropy(buffer + offset, chunk) != 0) {
			return -1;
		}
		offset += static_cast<int32_t>(chunk);
	}
	return 0;
}

// single-threaded runtime PAL returns main-thread __stack_low/__stack_high;
// under -sPROXY_TO_PTHREAD the engine thread runs on a pthread worker stack
void __wrap__Z43PalGetMaximumStackBounds_SingleThreadedWasmPPvS0_(void** lowest, void** highest) {
	*lowest = reinterpret_cast<void*>(emscripten_stack_get_end());
	*highest = reinterpret_cast<void*>(emscripten_stack_get_base());
}

} // extern "C"
