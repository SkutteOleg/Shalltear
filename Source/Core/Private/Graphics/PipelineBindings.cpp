#include "Graphics/PipelineBindings.h"

#include "Shalltear/Core/Graphics/RHIDevice.h"
#include "Shalltear/Core/Log.h"

#include <algorithm>
#include <cstring>

namespace Shalltear::RHI {

	void PipelineBindings::Add(const PipelineBinding& binding) {
		auto at = _list.begin();
		while (at != _list.end() && (at->set != binding.set ? at->set < binding.set : at->binding < binding.binding)) {
			++at;
		}
		if (at != _list.end() && at->set == binding.set && at->binding == binding.binding) {
			at->stages |= binding.stages;
			return;
		}
		_list.insert(at, binding);
	}

	bool PipelineBindings::Index(const char* call, const char* name) {
		std::memset(_slots, NO_BINDING_SLOT, sizeof(_slots));
		u32 at = 0;
		for (u32 set = 0; set < MAX_DESCRIPTOR_SETS; ++set) {
			_starts[set] = at;
			for (; at < _list.size() && _list[at].set == set; ++at) {
				if (set < TABLE_SET && _list[at].binding < SLOT_TABLE_SIZE) {
					_slots[set][_list[at].binding] = static_cast<u8>(at - _starts[set]);
				}
			}
			const u32 count = at - _starts[set];
			if (set != TABLE_SET && count > TransientSetWriter::MAX_WRITES) {
				SLT_LOG_ERROR("Graphics", "{}: '{}' reads {} set-{} resources, {} allowed", call, name, count, set,
							  TransientSetWriter::MAX_WRITES);
				return false;
			}
		}
		_starts[MAX_DESCRIPTOR_SETS] = at;
		if (at < _list.size()) {
			SLT_LOG_ERROR("Graphics", "{}: set idx exceeds the set-{} convention ('{}')", call, MAX_DESCRIPTOR_SETS - 1, name);
			return false;
		}
		return true;
	}

	u32 PipelineBindings::SlotOf(u32 set, u32 binding) const {
		const std::span<const PipelineBinding> bindings = OfSet(set);
		for (u32 slot = 0; slot < bindings.size(); ++slot) {
			if (bindings[slot].binding == binding) {
				return slot;
			}
		}
		return NO_BINDING_SLOT;
	}

	u32 PipelineBindings::CountSets() const {
		return _list.empty() ? 0 : _list.back().set + 1;
	}

	u32 CountDeclaredSets(std::span<const DescriptorBindingDesc> bindings) {
		u32 count = 0;
		for (const DescriptorBindingDesc& binding : bindings) {
			count = std::max(count, binding.set + 1);
		}
		return count;
	}

	bool CheckStageLimits(const PipelineBindings& bindings, const StageLimits& limits, const char* call, const char* name) {
		struct Kind {
			DescriptorType type;
			u32 limit;
			const char* plural;
		};
		const Kind kinds[] = {{DescriptorType::UniformBuffer, limits.uniformBuffers, "uniform blocks"},
							  {DescriptorType::StorageBuffer, limits.storageBuffers, "storage buffers"},
							  {DescriptorType::SampledTexture, limits.textures, "textures"},
							  {DescriptorType::Sampler, limits.samplers, "samplers"}};
		for (const ShaderStage stage : {ShaderStage::Vertex, ShaderStage::Pixel, ShaderStage::Compute}) {
			for (const Kind& kind : kinds) {
				u32 count = 0;
				for (const PipelineBinding& binding : bindings.GetAll()) {
					count += binding.set != TABLE_SET && binding.type == kind.type && HasFlag(binding.stages, stage) ? 1 : 0;
				}
				if (count > kind.limit) {
					SLT_LOG_ERROR("Graphics", "{}: '{}' reads {} {} in 1 stage ({} allowed on this device)", call, name, count, kind.plural, kind.limit);
					return false;
				}
			}
		}
		return true;
	}

} // namespace Shalltear::RHI
