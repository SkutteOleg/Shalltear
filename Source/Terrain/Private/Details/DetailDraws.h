#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Graphics/ProceduralRenderer.h"
#include "Shalltear/Core/Graphics/RHITypes.h"
#include "Shalltear/Core/Math/Vector.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Types.h"

#include <span>

namespace Shalltear {
	class ComputeContext;
	class MeshAsset;
} // namespace Shalltear

namespace Shalltear::RHI {
	class Device;
} // namespace Shalltear::RHI

namespace Shalltear::TerrainImpl {

	struct GPUDetailDraws;

	struct DetailDrawRange {
		// terrain-local
		Vec3 low{};
		Vec3 high{};
		InstanceRange draws;
		u16 kind = 0;
	};

	// draws of 1 view, rewritten per view step
	class DetailDraws {
	public:
		DetailDraws() = default;
		~DetailDraws();

		DetailDraws(const DetailDraws&) = delete;
		DetailDraws& operator=(const DetailDraws&) = delete;

		bool BeginFrame(RHI::Device& device, u32 chunks);
		RHI::BufferHandle GetBuffer() const { return _buffer; }
		const MeshAsset* GetGrassMesh();

		void BeginView(const Vec3& viewpoint);
		bool Write(ComputeContext& context, RHI::Device& device, const GPUDetailDraws& settings, u32 chunks, u32& outFirst);
		void AddRange(const DetailDrawRange& range) { _ranges.push_back(range); }
		std::span<const DetailDrawRange> GetRanges(const Vec3& viewpoint) const;
	private:
		RHI::BufferHandle _buffer;
		u32 _capacity = 0;
		u32 _refused = ~0u;
		u32 _used = 0;
		bool _hasView = false;
		Vec3 _viewpoint{};
		Vector<DetailDrawRange> _ranges{GetMemoryResource(MemTag::Scene)};
		MeshAsset* _grass = nullptr;
	};

} // namespace Shalltear::TerrainImpl
