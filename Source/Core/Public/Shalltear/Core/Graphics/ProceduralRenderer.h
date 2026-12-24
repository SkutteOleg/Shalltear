#pragma once

#include "Shalltear/Core/CoreAPI.h"
#include "Shalltear/Core/Graphics/MeshAsset.h"
#include "Shalltear/Core/Graphics/RHITypes.h"
#include "Shalltear/Core/Graphics/ShadowCasting.h"
#include "Shalltear/Core/Handle.h"
#include "Shalltear/Core/Math/Geometry.h"
#include "Shalltear/Core/Math/Matrix.h"
#include "Shalltear/Core/Math/Vector.h"
#include "Shalltear/Core/Scene/Component.h"
#include "Shalltear/Core/Types.h"

#include <span>

namespace Shalltear {

	class ComputeContext;
	class MaterialAsset;

	namespace RHI {
		class CommandList;
		class Device;
	} // namespace RHI

	namespace GraphicsInternal {
		struct ProceduralPlanInit;
		struct ProceduralContextInit;
		struct ProceduralFrame;
		struct ProceduralCulling;
	} // namespace GraphicsInternal

	// frame scoped, invalid after Declare
	class SHALLTEAR_CORE_API ProceduralPlan {
	public:
		explicit ProceduralPlan(const GraphicsInternal::ProceduralPlanInit& init);

		void SetBounds(const AABB& worldBounds);

		u32 AddItem(const Handle<MaterialAsset>& material, const Vec3& sortPoint, ShadowCasting castShadows = ShadowCasting::Off);

		u32 AddViewStep();

		// last item, drawn into camera depth read by later frames
		void KeepInCameraDepth();

		// last item, revision like GetCasterRevision's (LOD viewpoint excluded)
		void HideObjectsBehind(u64 revision);

		void Read(RHI::BufferHandle buffer, RHI::ResourceState state);
		void Write(RHI::BufferHandle buffer, RHI::ResourceState state);
	private:
		GraphicsInternal::ProceduralFrame* _frame = nullptr;
		u32 _renderer = 0;
		bool _inStep = false;
	};

	struct ProceduralView {
		Mat4 view = Mat4::Identity();
		Mat4 projection = Mat4::Identity();
		Vec3 cameraPosition{};
		Vec2I extent{1, 1};
		// time read by the view's shaders
		f32 time = 0.0f;
	};

	inline constexpr u32 INSTANCE_DRAW_STRIDE = 128;

	// must match ShalltearInstanceDrawInfo in InstanceDraws.hlsli
	struct InstanceDrawInfo {
		u64 vertexAddress = 0;
		f32 alphaClipThreshold = 0.0f;
		u32 flags = 0;
	};

	struct InstanceRange {
		u32 first = 0;
		u32 count = 0;
	};

	enum class ProceduralPass : u8 {
		Scene = 0,
		Prepass,
		Shadow,
		Value,
	};

	// view's viewpoint in each of its passes, shadow passes included
	struct ProceduralLODView {
		Vec3 origin{};
		// pixels per meter at 1 m, LOD bias included
		f32 scale = 1.0f;
		bool perspective = true;
	};

	class SHALLTEAR_CORE_API ProceduralContext {
	public:
		explicit ProceduralContext(const GraphicsInternal::ProceduralContextInit& init);

		u32 GetItem() const { return _item; }

		ProceduralPass GetPass() const { return _pass; }

		u32 GetValue() const { return _value; }

		bool Draw(std::span<const u8> pushConstants, u32 vertexCount, u32 instanceCount = 1);

		bool DrawIndirect(std::span<const u8> pushConstants, RHI::BufferHandle arguments, u64 offset = 0);

		// 16-bit indices
		bool DrawIndexed(std::span<const u8> pushConstants, RHI::BufferHandle indices, u32 indexCount, u32 instanceCount = 1);

		// world space, mesh winding. Item material should be a mesh surface
		bool DrawTriangles(std::span<const MeshVertex> vertices, bool receiveShadows);

		// draws = ShalltearPerDraw elements. Item material should be a mesh surface
		bool DrawInstances(const MeshAsset& mesh, u32 submesh, RHI::BufferHandle draws, std::span<const InstanceRange> ranges);

		const Mat4& GetView() const { return _view; }
		const Mat4& GetProjection() const { return _projection; }
		const Vec3& GetCameraPosition() const { return _cameraPosition; }
		Vec2I GetExtent() const { return _extent; }
		const ProceduralLODView& GetLODView() const { return _lodView; }
	private:
		bool BindItem(std::span<const u8> pushConstants, bool surface) const;

		RHI::CommandList* _cmd = nullptr;
		RHI::Device* _device = nullptr;
		const GraphicsInternal::ProceduralFrame* _frame = nullptr;
		u32 _flatItem = 0;
		u32 _item = 0;
		ProceduralPass _pass = ProceduralPass::Scene;
		u32 _value = 0;
		RHI::Format _colorFormat = RHI::Format::Unknown;
		RHI::Format _depthFormat = RHI::Format::Unknown;
		u32 _samples = 1;
		RHI::TextureHandle _sceneColor;
		RHI::TextureHandle _sceneDepth;
		RHI::TextureHandle _sceneNormals;
		RHI::TransientAllocation _viewBlock{};
		RHI::TextureHandle _shadowAtlas;
		RHI::TextureHandle _punctualAtlas;
		RHI::TextureHandle _environmentCube;
		RHI::TextureHandle _environmentCube2;
		RHI::TextureHandle _ambientOcclusion;
		u32* _drawCalls = nullptr;
		Mat4 _view = Mat4::Identity();
		Mat4 _projection = Mat4::Identity();
		Vec3 _cameraPosition{};
		Vec2I _extent{1, 1};
		Vec2 _casterBias{};
		ProceduralLODView _lodView;
	};

	class SHALLTEAR_CORE_API ProceduralRenderer : public Component {
	public:
		SLT_REFLECT_COMPONENT_ABSTRACT(ProceduralRenderer, Component)
		SLT_REFLECT_FIELD(_renderingLayerMask)
		SLT_END_REFLECT()

		~ProceduralRenderer() override;

		virtual void Declare(ProceduralPlan& plan) = 0;

		virtual void Record(ProceduralContext& context) = 0;

		virtual void RecordView(ComputeContext& context, const ProceduralView& view);

		// must change with shadow depth drawn in bounds (materials excluded), 0 = unknown
		virtual u64 GetCasterRevision(const ProceduralLODView&, [[maybe_unused]] f32 texelMeters) { return 0; }

		bool IsCulled() const { return _tested && !_drawn; }

		u32 GetRenderingLayerMask() const { return _renderingLayerMask; }
		void SetRenderingLayerMask(u32 mask) { _renderingLayerMask = mask; }

		// for kernels writing DrawInstances draws, frame scoped
		InstanceDrawInfo GetInstanceDrawInfo(const MeshAsset& mesh, const MaterialAsset& material, bool receiveShadows) const;
	protected:
		// overrides must call this
		void OnEnable() override;
		void OnDisable() override;
	private:
		friend struct GraphicsInternal::ProceduralCulling;
		u32 _renderingLayerMask = 1;
		bool _tested = false;
		bool _drawn = false;
	};

} // namespace Shalltear
