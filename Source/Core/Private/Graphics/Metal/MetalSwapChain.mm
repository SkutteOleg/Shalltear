#include "Graphics/Metal/MetalInternal.h"

#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Time.h"

#import <CoreFoundation/CoreFoundation.h>
#import <QuartzCore/QuartzCore.h>
#if !TARGET_OS_IPHONE
#import <AppKit/AppKit.h>
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace Shalltear::RHI {

	class DisplayVsyncClock {
	public:
		DisplayVsyncClock() = default;
		~DisplayVsyncClock() { Stop(); }

		DisplayVsyncClock(const DisplayVsyncClock&) = delete;
		DisplayVsyncClock& operator=(const DisplayVsyncClock&) = delete;

		bool Start(CADisplayLink* link, u32 displayId);
		void Stop();
		void OnTick(CADisplayLink* link);
		bool WaitNextTick(u64& lastTick, f64 timeoutSeconds);
		u64 CurrentTick();
		u32 GetDisplayId() const { return _displayId; }
	private:
		static constexpr f64 IDLE_PAUSE_SECONDS = 1.0;

		std::mutex _mutex;
		std::condition_variable _cv;
		std::thread _thread;
		CFRunLoopRef _runLoop = nullptr;
		CADisplayLink* _link = nil;
		u32 _displayId = 0;
		u64 _tick = 0;
		u64 _lastDemandTicks = 0;
		bool _ready = false;
		bool _paused = false;
		bool _stopped = false;
	};

} // namespace Shalltear::RHI

@interface ShalltearDisplayLinkTarget : NSObject {
	Shalltear::RHI::DisplayVsyncClock* _clock;
}
- (instancetype)initWithClock:(Shalltear::RHI::DisplayVsyncClock*)clock;
- (void)onDisplayLink:(CADisplayLink*)link;
@end

@implementation ShalltearDisplayLinkTarget
- (instancetype)initWithClock:(Shalltear::RHI::DisplayVsyncClock*)clock {
	self = [super init];
	if (self) {
		_clock = clock;
	}
	return self;
}

- (void)onDisplayLink:(CADisplayLink*)link {
	if (_clock) {
		_clock->OnTick(link);
	}
}
@end

namespace Shalltear::RHI {

	bool DisplayVsyncClock::Start(CADisplayLink* link, u32 displayId) {
		if (!link) {
			return false;
		}
		_link = link;
		_displayId = displayId;
		_lastDemandTicks = Time::GetTicks();
		_thread = std::thread([this]() {
			@autoreleasepool {
				[[NSThread currentThread] setName:@"ShalltearVsync"];
				CFRunLoopRef runLoop = CFRunLoopGetCurrent();
				CFRetain(runLoop);
				{
					std::lock_guard lock(_mutex);
					_runLoop = runLoop;
					_ready = true;
				}
				[_link addToRunLoop:[NSRunLoop currentRunLoop] forMode:NSRunLoopCommonModes];
				_cv.notify_all();
				CFRunLoopRun();
				[_link invalidate];
				_link = nil;
				{
					std::lock_guard lock(_mutex);
					_runLoop = nullptr;
				}
				CFRelease(runLoop);
			}
		});
		std::unique_lock lock(_mutex);
		_cv.wait(lock, [this] { return _ready; });
		return true;
	}

	void DisplayVsyncClock::Stop() {
		CFRunLoopRef runLoop = nullptr;
		{
			std::lock_guard lock(_mutex);
			_stopped = true;
			runLoop = _runLoop;
			if (runLoop) {
				CFRetain(runLoop);
			}
		}
		_cv.notify_all();
		if (runLoop) {
			CFRunLoopPerformBlock(runLoop, kCFRunLoopCommonModes, ^{
			  CFRunLoopStop(runLoop);
			});
			CFRunLoopWakeUp(runLoop);
			CFRelease(runLoop);
		}
		if (_thread.joinable()) {
			_thread.join();
		}
	}

	void DisplayVsyncClock::OnTick(CADisplayLink* link) {
		const u64 now = Time::GetTicks();
		const f64 ticksPerSec = static_cast<f64>(Time::GetTicksPerSecond());
		std::lock_guard lock(_mutex);
		++_tick;
		const bool idle = _lastDemandTicks != 0 && now > _lastDemandTicks &&
						  static_cast<f64>(now - _lastDemandTicks) / ticksPerSec > IDLE_PAUSE_SECONDS;
		if (idle && !_paused) {
			link.paused = YES;
			_paused = true;
		}
		_cv.notify_all();
	}

	bool DisplayVsyncClock::WaitNextTick(u64& lastTick, f64 timeoutSeconds) {
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::duration<f64>(timeoutSeconds);
		CFRunLoopRef wakeLoop = nullptr;
		CADisplayLink* link = nil;
		std::unique_lock lock(_mutex);
		_lastDemandTicks = Time::GetTicks();
		if (_paused && _runLoop) {
			_paused = false;
			wakeLoop = _runLoop;
			link = _link;
			CFRetain(wakeLoop);
		}
		if (wakeLoop) {
			lock.unlock();
			CFRunLoopPerformBlock(wakeLoop, kCFRunLoopCommonModes, ^{
			  if (link) {
				  link.paused = NO;
			  }
			});
			CFRunLoopWakeUp(wakeLoop);
			CFRelease(wakeLoop);
			lock.lock();
		}
		const bool ok = _cv.wait_until(lock, deadline, [&] { return _tick > lastTick || _stopped; });
		if (ok && !_stopped && _tick > lastTick) {
			lastTick = _tick;
			return true;
		}
		return false;
	}

	u64 DisplayVsyncClock::CurrentTick() {
		std::lock_guard lock(_mutex);
		return _tick;
	}

	namespace {

		Vec2I NativeExtent(Vec2I upright, SurfaceRotation rotation) {
			if (rotation == SurfaceRotation::Rotate90 || rotation == SurfaceRotation::Rotate270) {
				return {upright.y, upright.x};
			}
			return upright;
		}

#if !TARGET_OS_IPHONE
		NSScreen* ResolveScreenForWindow(NSWindow* nsWindow) {
			NSScreen* screen = nsWindow ? nsWindow.screen : nil;
			if (!screen) {
				screen = [NSScreen mainScreen];
			}
			if (!screen) {
				NSArray<NSScreen*>* screens = [NSScreen screens];
				if (screens.count > 0) {
					screen = screens[0];
				}
			}
			return screen;
		}

		u32 ScreenDisplayId(NSScreen* screen) {
			if (!screen) {
				return 0;
			}
			NSNumber* num = screen.deviceDescription[@"NSScreenNumber"];
			return num ? static_cast<u32>(num.unsignedIntValue) : 0;
		}
#endif

		bool EnsureDisplayClock(DeviceImpl& d, void* nativeDisplay) {
			if (d.usePresentedFallback) {
				return false;
			}
#if TARGET_OS_IPHONE
			(void)nativeDisplay;
			if (d.displayClock) {
				return true;
			}
			DisplayVsyncClock* clock = New<DisplayVsyncClock>(MemTag::Graphics);
			ShalltearDisplayLinkTarget* target = [[ShalltearDisplayLinkTarget alloc] initWithClock:clock];
			CADisplayLink* link = [CADisplayLink displayLinkWithTarget:target selector:@selector(onDisplayLink:)];
			if (!link) {
				Delete(clock);
				d.usePresentedFallback = true;
				return false;
			}
			if (@available(iOS 15.0, *)) {
				link.preferredFrameRateRange = CAFrameRateRangeMake(60.0f, 120.0f, 120.0f);
			}
			if (!clock->Start(link, 1)) {
				Delete(clock);
				d.usePresentedFallback = true;
				return false;
			}
			d.displayClock = clock;
			d.lastSyncedTick = 0;
			return true;
#else
			if (@available(macOS 14.0, *)) {
				@autoreleasepool {
					NSWindow* nsWindow = nativeDisplay ? (__bridge NSWindow*)nativeDisplay : nil;
					NSScreen* screen = ResolveScreenForWindow(nsWindow);
					if (!screen) {
						return false;
					}
					const u32 displayId = ScreenDisplayId(screen);
					if (d.displayClock && d.displayClock->GetDisplayId() == displayId) {
						return true;
					}
					d.StopDisplayClock();
					DisplayVsyncClock* clock = New<DisplayVsyncClock>(MemTag::Graphics);
					ShalltearDisplayLinkTarget* target = [[ShalltearDisplayLinkTarget alloc] initWithClock:clock];
					CADisplayLink* link = [screen displayLinkWithTarget:target selector:@selector(onDisplayLink:)];
					if (!link) {
						Delete(clock);
						d.usePresentedFallback = true;
						return false;
					}
					const f32 maxHz = screen.maximumFramesPerSecond > 1 ? static_cast<f32>(screen.maximumFramesPerSecond) : 60.0f;
					link.preferredFrameRateRange = CAFrameRateRangeMake(std::min(60.0f, maxHz), maxHz, maxHz);
					if (!clock->Start(link, displayId)) {
						Delete(clock);
						d.usePresentedFallback = true;
						return false;
					}
					d.displayClock = clock;
					d.lastSyncedTick = 0;
					return true;
				}
			}
			d.usePresentedFallback = true;
			return false;
#endif
		}

	} // anonymous namespace

	void DeviceImpl::StopDisplayClock() {
		if (displayClock) {
			displayClock->Stop();
			Delete(displayClock);
			displayClock = nullptr;
			lastSyncedTick = 0;
		}
	}

	bool ConfigureMetalLayer(SwapChainImpl& chain) {
		if (!chain.layer || !chain.device || !chain.device->device) {
			return false;
		}
		chain.rotation = chain.simulatedRotation;
		chain.size = NativeExtent(chain.nativeSize, chain.rotation);
		chain.layer.device = chain.device->device;
		chain.layer.pixelFormat = ToMetalPixelFormat(chain.format);
		// readback / screen capture needs CopyTextureToBuffer from swapchain images
		chain.layer.framebufferOnly = NO;
		if (chain.nativeSize.x > 0 && chain.nativeSize.y > 0) {
			chain.layer.drawableSize = CGSizeMake(static_cast<CGFloat>(chain.nativeSize.x), static_cast<CGFloat>(chain.nativeSize.y));
		}
#if !TARGET_OS_IPHONE
		if ([chain.layer respondsToSelector:@selector(setDisplaySyncEnabled:)]) {
			chain.layer.displaySyncEnabled = chain.vsync ? YES : NO;
		}
		// opaque full-width CAMetalLayers promote to direct-to-display scanout and cap nextDrawable to display Hz even with displaySyncEnabled = NO
		chain.layer.opaque = chain.vsync ? YES : NO;
#endif
		chain.layer.maximumDrawableCount = 3;
		chain.needsRecreate = false;
		return true;
	}

	void ReleaseSwapChainDrawable(SwapChainImpl& chain) {
		if (chain.currentImage.IsValid() && chain.device) {
			if (TextureResource* resource = chain.device->textures.Resolve(chain.currentImage)) {
				*resource = TextureResource{};
				chain.device->textures.Release(chain.currentImage.index);
			}
			chain.currentImage = {};
		}
		chain.currentDrawable = nil;
		chain.acquired = false;
	}

	SwapChain* Device::CreateSwapChainForWindow(const NativeSwapChainDesc& desc) {
		DeviceImpl* impl = _impl;
		SLT_MTL_ASSERT_MAIN_THREAD(impl);
		if ((desc.window.system != NativeWindowSystem::Cocoa && desc.window.system != NativeWindowSystem::UIKit) || !desc.window.window) {
			SLT_LOG_ERROR("Graphics", "CreateSwapChainForWindow: Metal swapchain requires a CAMetalLayer");
			return nullptr;
		}

		SwapChainImpl* chain = New<SwapChainImpl>(MemTag::Graphics);
		chain->device = impl;
		chain->window = desc.window;
		chain->layer = (__bridge CAMetalLayer*)desc.window.window;
		chain->format = Format::BGRA8Unorm;
		chain->nativeSize = desc.sizePx;
		chain->size = desc.sizePx;
		chain->vsync = desc.vsync;
		if (!impl->lost) {
			ConfigureMetalLayer(*chain);
		}

		SwapChain* swapChain = New<SwapChain>(MemTag::Graphics);
		swapChain->_impl = chain;
		impl->swapChains.push_back(swapChain);
		return swapChain;
	}

	void Device::DestroySwapChain(SwapChain* swapChain) {
		DeviceImpl* impl = _impl;
		SLT_MTL_ASSERT_MAIN_THREAD(impl);
		if (!swapChain) {
			return;
		}
		SwapChainImpl* chain = swapChain->_impl;
		ReleaseSwapChainDrawable(*chain);
		chain->layer = nil;
		std::erase(impl->swapChains, swapChain);
		Delete(chain);
		Delete(swapChain);
	}

	TextureHandle SwapChain::AcquireNextImage() {
		SwapChainImpl& chain = *_impl;
		DeviceImpl& d = *chain.device;
		SLT_MTL_ASSERT_MAIN_THREAD(&d);
		SLT_CORE_ASSERT_MSG(d.inFrame, "AcquireNextImage outside BeginFrame/EndFrame");
		SLT_CORE_ASSERT_MSG(!chain.acquired, "AcquireNextImage called twice in one frame");
		if (d.lost || !chain.layer || chain.nativeSize.x <= 0 || chain.nativeSize.y <= 0) {
			return {};
		}
		if (chain.needsRecreate) {
			ConfigureMetalLayer(chain);
		} else {
			const CGSize drawableSize = chain.layer.drawableSize;
			const Vec2I layerNative{static_cast<i32>(std::lround(drawableSize.width)),
									static_cast<i32>(std::lround(drawableSize.height))};
			if (layerNative.x > 0 && layerNative.y > 0 && layerNative != chain.nativeSize) {
				chain.nativeSize = layerNative;
				chain.size = NativeExtent(layerNative, chain.rotation);
			}
		}
		@autoreleasepool {
			const u64 displayTickBefore = d.displayClock ? d.displayClock->CurrentTick() : 0;
			const u64 acquireStart = Time::GetTicks();
			id<CAMetalDrawable> drawable = [chain.layer nextDrawable];
			const u64 acquireEnd = Time::GetTicks();
			if (acquireEnd > acquireStart) {
				d.frameAcquireTicks += acquireEnd - acquireStart;
			}
			if (d.displayClock && d.displayClock->CurrentTick() > displayTickBefore) {
				d.frameAcquireCrossedTick = true;
			}
			if (!drawable || !drawable.texture) {
				return {};
			}
			chain.currentDrawable = drawable;
			id<MTLTexture> tex = drawable.texture;

			TextureResource created;
			created.texture = tex;
			created.view = tex;
			created.size = {static_cast<i32>(tex.width), static_cast<i32>(tex.height)};
			created.format = chain.format;
			created.usage = TextureUsage::RenderTarget | TextureUsage::TransferSrc;
			created.mipLevels = 1;
			created.samples = 1;
			created.arrayLayers = 1;
			created.depth = 1;
			created.dimension = TextureDimension::Texture2D;
			created.state = ResourceState::Undefined;
			created.external = true;

			auto [index, generation] = d.textures.Acquire();
			d.textures.slots[index].resource = std::move(created);
			chain.currentImage = TextureHandle{index, generation};
			chain.acquired = true;
			return chain.currentImage;
		}
	}

	void SwapChain::Present() {
		SwapChainImpl& chain = *_impl;
		DeviceImpl& d = *chain.device;
		SLT_MTL_ASSERT_MAIN_THREAD(&d);
		SLT_CORE_ASSERT_MSG(!d.inFrame, "Present must be called after EndFrame");
		if (!chain.acquired || !chain.currentDrawable) {
			ReleaseSwapChainDrawable(chain);
			return;
		}
		@autoreleasepool {
			id<CAMetalDrawable> drawable = chain.currentDrawable;
			std::shared_ptr<PresentSyncState> syncState = d.usePresentedFallback ? chain.presentSync : nullptr;
			u64 presentId = 0;
			if (syncState) {
				std::lock_guard lock(syncState->mutex);
				presentId = ++syncState->submitted;
			}
			auto markPresented = [syncState, presentId]() {
				if (!syncState) {
					return;
				}
				std::lock_guard lock(syncState->mutex);
				if (presentId > syncState->completed) {
					syncState->completed = presentId;
				}
				syncState->cv.notify_all();
			};
#if !TARGET_OS_SIMULATOR
			if (syncState) {
				[drawable addPresentedHandler:^(id<MTLDrawable>) {
				  markPresented();
				}];
			}
#endif

			if (!d.lost && d.queue) {
				id<MTLCommandBuffer> cmdBuf = [d.queue commandBuffer];
#if TARGET_OS_SIMULATOR
				if (syncState) {
					[cmdBuf addCompletedHandler:^(id<MTLCommandBuffer>) {
					  markPresented();
					}];
				}
#endif
				[cmdBuf presentDrawable:drawable];
				[cmdBuf commit];
			} else {
				markPresented();
			}
			ReleaseSwapChainDrawable(chain);
		}
	}

	void SwapChain::Recreate(Vec2I newSizePx, bool vsync) {
		SwapChainImpl& chain = *_impl;
		DeviceImpl& d = *chain.device;
		SLT_MTL_ASSERT_MAIN_THREAD(&d);
		chain.nativeSize = newSizePx;
		chain.size = NativeExtent(newSizePx, chain.rotation);
		chain.vsync = vsync;
		if (!d.lost) {
			ConfigureMetalLayer(chain);
		} else {
			chain.needsRecreate = true;
		}
	}

	Format SwapChain::GetFormat() const {
		return _impl->format;
	}

	Vec2I SwapChain::GetSize() const {
		return _impl->size;
	}

	bool SwapChain::GetVSync() const {
		return _impl->vsync;
	}

	SurfaceRotation SwapChain::GetRotation() const {
		return _impl->rotation;
	}

	void SwapChain::SimulateRotation(SurfaceRotation rotation) {
		_impl->simulatedRotation = rotation;
		_impl->needsRecreate = true;
	}

	FrameSync DeviceImpl::SyncFrame(std::span<SwapChain* const> presented, f64 refreshSeconds, u64 frameStartTicks) {
		FrameSync sync;
		if (presented.empty()) {
			return sync;
		}
		DeviceImpl& d = *presented[0]->_impl->device;
		SLT_MTL_ASSERT_MAIN_THREAD(&d);
		SLT_CORE_ASSERT_MSG(!d.inFrame, "SyncFrame must be called after EndFrame");

		const f64 frequency = static_cast<f64>(Time::GetTicksPerSecond());
		const u64 now = Time::GetTicks();
		const f64 frameSeconds = refreshSeconds > 0.0 ? refreshSeconds : 1.0 / 60.0;
		const f64 acquireSeconds = frequency > 0.0 ? static_cast<f64>(d.frameAcquireTicks) / frequency : 0.0;
		const f64 cpu = ActiveFrameCPUSeconds(frameStartTicks, now, d.frameAcquireTicks, frequency);
		const f64 gpu = d.gpuFrameSeconds ? d.gpuFrameSeconds->load(std::memory_order_relaxed) : PRESENT_WORK_UNKNOWN;

		bool anyWaits = false;
		void* targetDisplay = nullptr;
		for (SwapChain* swapChain : presented) {
			const SwapChainImpl& chain = *swapChain->_impl;
			if (!chain.vsync || !d.supportsDisplaySync) {
				continue;
			}
			++sync.waitable;
			anyWaits = true;
			if (!targetDisplay && chain.window.system == NativeWindowSystem::Cocoa && chain.window.display) {
				targetDisplay = chain.window.display;
			}
		}

		const u32 depth = anyWaits ? d.presentQueue.depth : 2;
		const u32 behind = depth - 1;
		if (d.timelineCounter > behind) {
			d.WaitForSubmission(d.timelineCounter - behind);
		}

		bool drainedAcquire = false;
		if (anyWaits && !d.lost) {
			const f64 timeoutSec = PresentWaitTimeout(frameSeconds);
			if (EnsureDisplayClock(d, targetDisplay)) {
				// sustained nextDrawable blocking across vsync ticks means all drawables are queued; skip one submit to re-lock on DisplayLink
				const bool stalledAcquire =
					ShouldDrainBlockedAcquire(d.frameAcquireCrossedTick, acquireSeconds, cpu, gpu, frameSeconds);
				d.acquireStallStreak = stalledAcquire ? (d.acquireStallStreak + 1) : 0;
				if (d.acquireDrainCooldown == 0 && d.acquireStallStreak >= PRESENT_ACQUIRE_STALL_STREAK) {
					d.lastSyncedTick = d.displayClock->CurrentTick();
					d.acquireStallStreak = 0;
					d.acquireDrainCooldown = PRESENT_ACQUIRE_DRAIN_COOLDOWN;
					drainedAcquire = true;
				}
				if (d.displayClock->WaitNextTick(d.lastSyncedTick, timeoutSec)) {
					sync.synced = sync.waitable;
				}
			} else {
				const auto deadline = std::chrono::steady_clock::now() + std::chrono::duration<f64>(timeoutSec);
				for (SwapChain* swapChain : presented) {
					SwapChainImpl& chain = *swapChain->_impl;
					if (!chain.vsync || !d.supportsDisplaySync) {
						continue;
					}
					PresentSyncState& syncState = *chain.presentSync;
					std::unique_lock lock(syncState.mutex);
					const u64 target = syncState.submitted > behind ? syncState.submitted - behind : 0;
					if (target == 0 || syncState.completed >= target ||
						syncState.cv.wait_until(lock, deadline, [&] { return syncState.completed >= target; })) {
						++sync.synced;
					}
				}
			}
		}

		if (d.acquireDrainCooldown > 0 && !drainedAcquire) {
			--d.acquireDrainCooldown;
		}

		if (sync.synced > 0 && !drainedAcquire && frameStartTicks != 0 && frameStartTicks <= now) {
			const f64 work = gpu >= 0.0 ? cpu + gpu : PRESENT_WORK_UNKNOWN;
			const f64 latency = depth <= 1 ? static_cast<f64>(Time::GetTicks() - frameStartTicks) / frequency : 0.0;
			d.presentQueue = AdvancePresentQueue(d.presentQueue, work, latency, frameSeconds);
		}
		return sync;
	}

	FrameSync SyncFrame(std::span<SwapChain* const> presented, f64 refreshSeconds, u64 frameStartTicks) {
		return DeviceImpl::SyncFrame(presented, refreshSeconds, frameStartTicks);
	}

} // namespace Shalltear::RHI
