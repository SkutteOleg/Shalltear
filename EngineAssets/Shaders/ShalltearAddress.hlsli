#ifndef SHALLTEAR_ADDRESS_HLSLI
#define SHALLTEAR_ADDRESS_HLSLI

// 8 bytes, 8-byte aligned on each target

#if SHALLTEAR_TARGET_WGSL

typedef uint2 ShalltearAddress;
typedef uint ShalltearAddressOffset;

#if SHALLTEAR_KERNEL
[[vk::binding(1, 3)]] RWByteAddressBuffer sltHeap;
#else
[[vk::binding(1, 3)]] ByteAddressBuffer sltHeap;
#endif

#define SHALLTEAR_LOAD(Type, address, alignment) sltHeap.Load<Type>((address).x)
#define SHALLTEAR_STORE(Type, address, value, alignment) sltHeap.Store<Type>((address).x, value)
#define SHALLTEAR_PUSH_BLOCK(Type, name) [[vk::binding(0, 3)]] cbuffer ShalltearPush { Type name; };

#define ShalltearAddressAdd(address, bytes) ShalltearAddress((address).x + (bytes), 0u)
#define ShalltearAddressIsNull(address) ((address).x == 0u)
#define ShalltearAddressFromWords(low, high) ShalltearAddress((low), 0u)

// 1 word per binding (sets 0-1), must match BASES_PER_SET in WebGPUInternal.h
#define SHALLTEAR_BASE_BINDINGS 32u
[[vk::binding(2, 3)]] cbuffer ShalltearBases {
	uint4 sltBases[16];
};

uint ShalltearBufferBase(uint space, uint slot) {
	uint index = space * SHALLTEAR_BASE_BINDINGS + slot;
	return sltBases[index >> 2][index & 3u];
}

#if SHALLTEAR_KERNEL
struct ShalltearRWBuffer {
	uint base;

	uint Load(uint offset) { return sltHeap.Load(base + offset); }
	uint2 Load2(uint offset) { return sltHeap.Load2(base + offset); }
	uint3 Load3(uint offset) { return sltHeap.Load3(base + offset); }
	uint4 Load4(uint offset) { return sltHeap.Load4(base + offset); }
	void Store(uint offset, uint value) { sltHeap.Store(base + offset, value); }
	void Store2(uint offset, uint2 value) { sltHeap.Store2(base + offset, value); }
	void Store3(uint offset, uint3 value) { sltHeap.Store3(base + offset, value); }
	void Store4(uint offset, uint4 value) { sltHeap.Store4(base + offset, value); }
	void InterlockedAdd(uint offset, uint value) { sltHeap.InterlockedAdd(base + offset, value); }
	void InterlockedAdd(uint offset, uint value, out uint original) { sltHeap.InterlockedAdd(base + offset, value, original); }
	void InterlockedAnd(uint offset, uint value) { sltHeap.InterlockedAnd(base + offset, value); }
	void InterlockedAnd(uint offset, uint value, out uint original) { sltHeap.InterlockedAnd(base + offset, value, original); }
	void InterlockedOr(uint offset, uint value) { sltHeap.InterlockedOr(base + offset, value); }
	void InterlockedOr(uint offset, uint value, out uint original) { sltHeap.InterlockedOr(base + offset, value, original); }
	void InterlockedXor(uint offset, uint value) { sltHeap.InterlockedXor(base + offset, value); }
	void InterlockedXor(uint offset, uint value, out uint original) { sltHeap.InterlockedXor(base + offset, value, original); }
	void InterlockedMin(uint offset, uint value) { sltHeap.InterlockedMin(base + offset, value); }
	void InterlockedMin(uint offset, uint value, out uint original) { sltHeap.InterlockedMin(base + offset, value, original); }
	void InterlockedMax(uint offset, uint value) { sltHeap.InterlockedMax(base + offset, value); }
	void InterlockedMax(uint offset, uint value, out uint original) { sltHeap.InterlockedMax(base + offset, value, original); }
	void InterlockedExchange(uint offset, uint value, out uint original) { sltHeap.InterlockedExchange(base + offset, value, original); }
	void InterlockedCompareExchange(uint offset, uint compare, uint value, out uint original) {
		sltHeap.InterlockedCompareExchange(base + offset, compare, value, original);
	}
	void InterlockedCompareStore(uint offset, uint compare, uint value) { sltHeap.InterlockedCompareStore(base + offset, compare, value); }
};

// binding never read, declared for matching reflection on both targets
#define SHALLTEAR_RW_BUFFER(name, slot, space) \
	[[vk::binding(slot, space)]] RWByteAddressBuffer name##Binding; \
	static ShalltearRWBuffer name = {ShalltearBufferBase(space, slot)};
#endif

#else

typedef uint64_t ShalltearAddress;
typedef uint64_t ShalltearAddressOffset;

#define SHALLTEAR_LOAD(Type, address, alignment) vk::RawBufferLoad<Type>(address, alignment)
#define SHALLTEAR_STORE(Type, address, value, alignment) vk::RawBufferStore<Type>(address, value, alignment)
#define SHALLTEAR_PUSH_BLOCK(Type, name) [[vk::push_constant]] Type name;

#define ShalltearAddressAdd(address, bytes) ((address) + (bytes))
#define ShalltearAddressIsNull(address) ((address) == 0)
#define ShalltearAddressFromWords(low, high) (uint64_t(low) | (uint64_t(high) << 32))

typedef RWByteAddressBuffer ShalltearRWBuffer;
#define SHALLTEAR_RW_BUFFER(name, slot, space) [[vk::binding(slot, space)]] RWByteAddressBuffer name;

#endif

#endif
