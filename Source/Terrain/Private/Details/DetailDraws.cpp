#include "Details/DetailDraws.h"

#include "Shalltear/Core/Asset/AssetDatabase.h"
#include "Shalltear/Core/Graphics/FramePass.h"
#include "Shalltear/Core/Graphics/MeshAsset.h"
#include "Shalltear/Core/Graphics/RHIDevice.h"
#include "Shalltear/Core/Graphics/RenderSystem.h"
#include "Shalltear/Core/Graphics/ShaderAsset.h"
#include "Shalltear/Core/Log.h"

#include "Details/DetailFormat.h"
#include "TerrainShaders.h"

#include <algorithm>
#include <cstring>

namespace Shalltear::TerrainImpl {

	namespace {

		constexpr u64 CHUNK_BYTES = u64{DETAIL_CHUNK} * INSTANCE_DRAW_STRIDE;

		Handle<ShaderAsset> _kernel;
		bool _kernelWarned = false;

		Handle<ShaderAsset> LoadKernel() {
			if (_kernel.IsValid()) {
				return _kernel;
			}
			Asset* asset = AssetDatabase::LoadAssetByGuid(DetailDrawsKernel);
			if (asset && asset->GetAssetTypeId() == StringHash("ShaderAsset")) {
				_kernel = Handle<ShaderAsset>(static_cast<ShaderAsset*>(asset));
				return _kernel;
			}
			if (!_kernelWarned) {
				_kernelWarned = true;
				SLT_LOG_WARN("Terrain", "engine://Shaders/Terrain/TerrainDetailDraws.hlsl can't be loaded (terrain details with a mesh surface not drawn)");
			}
			return {};
		}

		MeshAsset* MakeGrassMesh() {
			MeshAsset* mesh = New<MeshAsset>(MemTag::Scene);
			mesh->virtualPath = "TerrainGrass";
			for (const Vec3& across : {Vec3(1.0f, 0.0f, 0.0f), Vec3(0.0f, 0.0f, 1.0f)}) {
				const u32 first = static_cast<u32>(mesh->vertices.size());
				for (const Vec2 corner : {Vec2(0.0f, 0.0f), Vec2(1.0f, 0.0f), Vec2(1.0f, 1.0f), Vec2(0.0f, 1.0f)}) {
					MeshVertex vertex;
					vertex.position = across * (corner.x - 0.5f) + Vec3(0.0f, corner.y, 0.0f);
					vertex.normal = Vec3(0.0f, 1.0f, 0.0f);
					vertex.tangent = across;
					vertex.u = corner.x;
					vertex.v = 1.0f - corner.y;
					mesh->vertices.push_back(vertex);
				}
				for (const u32 corner : {0u, 1u, 2u, 0u, 2u, 3u, 2u, 1u, 0u, 3u, 2u, 0u}) {
					mesh->indices.push_back(first + corner);
				}
			}
			SubMesh part;
			part.indexCount = static_cast<u32>(mesh->indices.size());
			part.bounds = AABB(Vec3(-0.5f, 0.0f, -0.5f), Vec3(0.5f, 1.0f, 0.5f));
			mesh->bounds = part.bounds;
			mesh->submeshes.push_back(part);
			mesh->NotifyLoaded();
			return mesh;
		}

	} // anonymous namespace

	DetailDraws::~DetailDraws() {
		if (RHI::Device* device = RenderSystem::GetDevice(); device && _buffer.IsValid()) {
			device->DestroyResource(_buffer);
		}
		if (_grass) {
			_grass->NotifyUnloaded();
			Delete(_grass);
		}
	}

	bool DetailDraws::BeginFrame(RHI::Device& device, u32 chunks) {
		_ranges.clear();
		_hasView = false;
		if (chunks <= _capacity) {
			return _buffer.IsValid();
		}
		if (chunks >= _refused) {
			return false;
		}
		if (_buffer.IsValid()) {
			device.DestroyResource(_buffer);
		}
		_capacity = std::max(chunks, _capacity + _capacity / 2);
		RHI::BufferDesc desc;
		desc.size = _capacity * CHUNK_BYTES;
		desc.usage = RHI::BufferUsage::Storage | RHI::BufferUsage::DeviceAddress;
		desc.debugName = "TerrainDetailDraws";
		_buffer = device.CreateBufferResource(desc);
		if (!_buffer.IsValid()) {
			SLT_LOG_ERROR("Terrain", "couldn't make the detail draws buffer ({} B)", desc.size);
			_capacity = 0;
			_refused = chunks;
		}
		return _buffer.IsValid();
	}

	const MeshAsset* DetailDraws::GetGrassMesh() {
		if (!_grass) {
			_grass = MakeGrassMesh();
		}
		return _grass;
	}

	void DetailDraws::BeginView(const Vec3& viewpoint) {
		_ranges.clear();
		_used = 0;
		_viewpoint = viewpoint;
		_hasView = true;
	}

	bool DetailDraws::Write(ComputeContext& context, RHI::Device& device, const GPUDetailDraws& settings, u32 chunks, u32& outFirst) {
		const Handle<ShaderAsset> kernel = LoadKernel();
		if (!kernel.IsValid() || !_buffer.IsValid() || chunks == 0 || _used + chunks > _capacity) {
			return false;
		}
		const RHI::TransientAllocation block = device.AllocateTransient(sizeof(GPUDetailDraws), 16);
		if (!block.IsValid()) {
			return false;
		}
		std::memcpy(block.cpu, &settings, sizeof(GPUDetailDraws));
		GPUDetailDrawsPush push;
		push.settings = device.GetBufferDeviceAddress(block.buffer) + block.offset;
		push.draws = device.GetBufferDeviceAddress(_buffer) + _used * CHUNK_BYTES;
		if (!context.Dispatch(kernel, {}, {}, {reinterpret_cast<const u8*>(&push), sizeof(push)}, chunks * (DETAIL_CHUNK / DETAIL_DRAW_GROUP))) {
			return false;
		}
		outFirst = _used * DETAIL_CHUNK;
		_used += chunks;
		return true;
	}

	std::span<const DetailDrawRange> DetailDraws::GetRanges(const Vec3& viewpoint) const {
		const bool same = _hasView && _viewpoint.x == viewpoint.x && _viewpoint.y == viewpoint.y && _viewpoint.z == viewpoint.z;
		return same ? std::span<const DetailDrawRange>(_ranges.data(), _ranges.size()) : std::span<const DetailDrawRange>{};
	}

} // namespace Shalltear::TerrainImpl
