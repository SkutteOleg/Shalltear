#include "Graphics/PipelineBindings.h"

#include "Shalltear/Core/Graphics/RHIDevice.h"

namespace Shalltear::RHI {

	static_assert(TransientSetWriter::MAX_WRITES <= NO_BINDING_SLOT);

	u32 TransientSetWriter::SlotOf(u32 binding) const {
		if (!_device) {
			return NO_BINDING_SLOT;
		}
		return binding < SLOT_TABLE_SIZE ? _slots[binding] : SearchSlot(binding);
	}

	bool TransientSetWriter::Reads(u32 binding) const {
		return SlotOf(binding) != NO_BINDING_SLOT;
	}

	void TransientSetWriter::Stage(u32 binding, const StagedWrite& write) {
		if (const u32 slot = SlotOf(binding); slot != NO_BINDING_SLOT) {
			_writes[slot] = write;
			_written |= 1u << slot;
		}
	}

	TransientSetWriter& TransientSetWriter::WriteUniformBuffer(u32 binding, BufferHandle buffer, u64 offset, u64 range) {
		Stage(binding, {offset, range, buffer.index, buffer.generation, DescriptorType::UniformBuffer});
		return *this;
	}

	TransientSetWriter& TransientSetWriter::WriteStorageBuffer(u32 binding, BufferHandle buffer, u64 offset, u64 range) {
		Stage(binding, {offset, range, buffer.index, buffer.generation, DescriptorType::StorageBuffer});
		return *this;
	}

	TransientSetWriter& TransientSetWriter::WriteTexture(u32 binding, TextureHandle texture) {
		Stage(binding, {0, 0, texture.index, texture.generation, DescriptorType::SampledTexture});
		return *this;
	}

	TransientSetWriter& TransientSetWriter::WriteSampler(u32 binding, SamplerHandle sampler) {
		Stage(binding, {0, 0, sampler.index, sampler.generation, DescriptorType::Sampler});
		return *this;
	}

} // namespace Shalltear::RHI
