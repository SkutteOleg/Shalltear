#include "Graphics/CommandAudit.h"
#include "Graphics/PresentPolicy.h"

#include "Shalltear/Core/Graphics/RHICommandList.h"
#include "Shalltear/Core/Graphics/RHIDevice.h"
#include "Shalltear/Core/Graphics/RHISwapChain.h"
#include "Shalltear/Core/Log.h"

namespace Shalltear::RHI {

	namespace {

		const AdapterInfo _noAdapter{};

	} // anonymous namespace

	void SetCommandAudit(CommandAudit*) {
	}

	FrameSync SyncFrame(std::span<SwapChain* const>, f64, u64) {
		return {};
	}

	TransientSetWriter& TransientSetWriter::WriteUniformBuffer(u32, BufferHandle, u64, u64) {
		return *this;
	}

	TransientSetWriter& TransientSetWriter::WriteStorageBuffer(u32, BufferHandle, u64, u64) {
		return *this;
	}

	TransientSetWriter& TransientSetWriter::WriteTexture(u32, TextureHandle) {
		return *this;
	}

	TransientSetWriter& TransientSetWriter::WriteSampler(u32, SamplerHandle) {
		return *this;
	}

	TransientSet TransientSetWriter::Commit() {
		return {};
	}

	Device* Device::Create(const DeviceDesc&) {
		SLT_LOG_ERROR("Graphics", "WebGPU device creation isn't supported");
		return nullptr;
	}

	void Device::Destroy(Device*) {
	}

	std::span<const AdapterInfo> Device::GetAdapters() const {
		return {};
	}

	const AdapterInfo& Device::GetSelectedAdapter() const {
		return _noAdapter;
	}

	u32 Device::GetSupportedSampleCounts(Format, TextureUsage) const {
		return 1;
	}

	bool Device::SupportsFormat(Format, TextureUsage) const {
		return false;
	}

	str Device::BuildReport() const {
		return {};
	}

	BufferHandle Device::CreateBufferResource(const BufferDesc&) {
		return {};
	}

	TextureHandle Device::CreateTextureResource(const TextureDesc&) {
		return {};
	}

	SamplerHandle Device::CreateSamplerResource(const SamplerDesc&) {
		return {};
	}

	PipelineHandle Device::CreateGraphicsPipeline(const GraphicsPipelineDesc&) {
		return {};
	}

	PipelineHandle Device::CreateComputePipeline(const ComputePipelineDesc&) {
		return {};
	}

	void Device::DestroyResource(BufferHandle) {
	}

	void Device::DestroyResource(TextureHandle) {
	}

	void Device::DestroyResource(SamplerHandle) {
	}

	void Device::DestroyResource(PipelineHandle) {
	}

	u32 Device::GetTableIndex(TextureHandle) {
		return TABLE_NONE;
	}

	u32 Device::GetTableIndex(SamplerHandle) {
		return TABLE_NONE;
	}

	u64 Device::GetBufferDeviceAddress(BufferHandle) const {
		return 0;
	}

	void* Device::GetMappedPointer(BufferHandle) const {
		return nullptr;
	}

	bool Device::IsAlive(TextureHandle) const {
		return false;
	}

	Vec2I Device::GetTextureSize(TextureHandle) const {
		return {};
	}

	Format Device::GetTextureFormat(TextureHandle) const {
		return {};
	}

	TextureUsage Device::GetTextureUsage(TextureHandle) const {
		return {};
	}

	ResourceState Device::GetTextureState(TextureHandle) const {
		return {};
	}

	void Device::UploadBuffer(BufferHandle, std::span<const u8>, u64) {
	}

	void Device::UploadTexture(TextureHandle, std::span<const u8>, u32, u32) {
	}

	void Device::UploadTextureRegion(TextureHandle, std::span<const u8>, RectI, u32) {
	}

	void Device::GenerateMips(TextureHandle) {
	}

	void Device::ReadbackTexture(TextureHandle, std::span<u8>, u32, u32) {
	}

	void Device::ReadbackBuffer(BufferHandle, std::span<u8>, u64) {
	}

	SwapChain* Device::CreateSwapChainForWindow(const NativeSwapChainDesc&) {
		return nullptr;
	}

	void Device::DestroySwapChain(SwapChain*) {
	}

	CommandList* Device::BeginFrame() {
		return nullptr;
	}

	void Device::EndFrame() {
	}

	bool Device::IsInFrame() const {
		return false;
	}

	TransientAllocation Device::AllocateTransient(u64, u64) {
		return {};
	}

	TransientSetWriter Device::CreateTransientSet(PipelineHandle, u32) {
		return {};
	}

	void Device::LoadPipelineCache(std::span<const u8>) {
	}

	size_t Device::SavePipelineCache(std::span<u8>) const {
		return 0;
	}

	VideoMemoryInfo Device::GetVideoMemoryInfo() const {
		return {};
	}

	u32 Device::GetLiveBufferCount() const {
		return 0;
	}

	u32 Device::GetLiveTextureCount() const {
		return 0;
	}

	u32 Device::GetLiveSamplerCount() const {
		return 0;
	}

	u32 Device::GetLivePipelineCount() const {
		return 0;
	}

	void Device::WaitIdle() {
	}

	void Device::FreeDestroyedResources() {
	}

	bool Device::IsLost() const {
		return false;
	}

	bool Device::Recover() {
		return false;
	}

	u32 Device::GetFailedRebuildCount() const {
		return 0;
	}

	void Device::SimulateLoss(u32) {
	}

	void CommandList::TransitionTexture(TextureHandle, ResourceState) {
	}

	void CommandList::TransitionBuffer(BufferHandle, ResourceState) {
	}

	void CommandList::UnorderedAccessBarrier(BufferHandle) {
	}

	void CommandList::BeginRenderPass(const RenderPassDesc&) {
	}

	void CommandList::EndRenderPass() {
	}

	void CommandList::SetPipeline(PipelineHandle) {
	}

	void CommandList::SetFrontFace(FrontFace) {
	}

	void CommandList::SetDepthBias(f32, f32) {
	}

	void CommandList::SetViewportScissor(RectI) {
	}

	void CommandList::SetScissor(RectI) {
	}

	void CommandList::BindTransientSet(u32, TransientSet) {
	}

	void CommandList::PushConstants(std::span<const u8>) {
	}

	void CommandList::BindIndexBuffer(BufferHandle, bool) {
	}

	void CommandList::Draw(u32, u32) {
	}

	void CommandList::DrawIndexed(u32, u32, u32) {
	}

	void CommandList::DrawIndirect(BufferHandle, u64) {
	}

	void CommandList::Dispatch(u32, u32, u32) {
	}

	void CommandList::DispatchIndirect(BufferHandle, u64) {
	}

	void CommandList::CopyBufferRegion(BufferHandle, BufferHandle, u64, u64, u64) {
	}

	void CommandList::CopyBufferToTexture(BufferHandle, TextureHandle, u32) {
	}

	void CommandList::CopyTextureToBuffer(TextureHandle, BufferHandle, u64, u32, u32) {
	}

	void CommandList::GenerateMips(TextureHandle) {
	}

	void CommandList::ResolveTexture(TextureHandle, TextureHandle) {
	}

	void CommandList::Breadcrumb(const char*) {
	}

	TextureHandle SwapChain::AcquireNextImage() {
		return {};
	}

	void SwapChain::Present() {
	}

	void SwapChain::Recreate(Vec2I, bool) {
	}

	Format SwapChain::GetFormat() const {
		return {};
	}

	Vec2I SwapChain::GetSize() const {
		return {};
	}

	bool SwapChain::GetVSync() const {
		return true;
	}

	SurfaceRotation SwapChain::GetRotation() const {
		return SurfaceRotation::None;
	}

	void SwapChain::SimulateRotation(SurfaceRotation) {
	}

} // namespace Shalltear::RHI
