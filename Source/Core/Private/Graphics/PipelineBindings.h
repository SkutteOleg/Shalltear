#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/CoreAPI.h"
#include "Shalltear/Core/Graphics/RHITypes.h"

#include <span>

namespace Shalltear::RHI {

	inline constexpr u32 NO_BINDING_SLOT = 0xFF;
	inline constexpr u32 SLOT_TABLE_SIZE = 32;

	struct PipelineBinding {
		u32 set = 0;
		u32 binding = 0;
		DescriptorType type = DescriptorType::UniformBuffer;
		ShaderStage stages = ShaderStage::None;
		TextureDimension dimension = TextureDimension::Texture2D;
		bool integer = false;
		bool multisampled = false;
	};

	class SHALLTEAR_CORE_API PipelineBindings {
	public:
		void Add(const PipelineBinding& binding);
		bool Index(const char* call, const char* name);

		std::span<const PipelineBinding> GetAll() const { return {_list.data(), _list.size()}; }
		// slots valid only after Index
		std::span<const PipelineBinding> OfSet(u32 set) const { return {_list.data() + _starts[set], _starts[set + 1] - _starts[set]}; }
		u32 SlotOf(u32 set, u32 binding) const;
		const u8 (&SlotsOf(u32 set) const)[SLOT_TABLE_SIZE] { return _slots[set]; }
		u32 CountSets() const;
	private:
		Vector<PipelineBinding> _list{GetMemoryResource(MemTag::Graphics)};
		u32 _starts[MAX_DESCRIPTOR_SETS + 1] = {};
		u8 _slots[TABLE_SET][SLOT_TABLE_SIZE] = {};
	};

	u32 CountDeclaredSets(std::span<const DescriptorBindingDesc> bindings);

	struct StageLimits {
		u32 uniformBuffers = 0;
		u32 storageBuffers = 0;
		u32 textures = 0;
		u32 samplers = 0;
	};

	SHALLTEAR_CORE_API bool CheckStageLimits(const PipelineBindings& bindings, const StageLimits& limits, const char* call, const char* name);

} // namespace Shalltear::RHI
