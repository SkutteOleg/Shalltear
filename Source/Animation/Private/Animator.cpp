#include "Shalltear/Animation/Animator.h"

#include "AnimationPass.h"
#include "AnimationSettings.h"
#include "Binder.h"
#include "ClipSampler.h"
#include "PoseOps.h"
#include "Retarget.h"

#include "Shalltear/Core/Asset/AssetCues.h"
#include "Shalltear/Core/Asset/AssetDatabase.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Math/MathUtil.h"
#include "Shalltear/Core/Math/Quat.h"

#include <algorithm>

namespace Shalltear {

	namespace {

		constexpr f32 CAPTURE_FALLBACK_STEP = 1.0f / 60.0f;

		f32 ClipTime(const AnimationClip& asset, f32 speed, f32 normalized) {
			if (speed == 0.0f) {
				return 0.0f;
			}
			return speed > 0.0f ? normalized * asset.length : -normalized * asset.length;
		}

		f32 SampleAt(const AnimationClip& asset, f32 speed, f32 normalized) {
			return AnimationImpl::WrapTime(ClipTime(asset, speed, normalized), asset.length, asset.loop);
		}

		BoneTransform RestPose(const SkeletonAsset& skeleton, i16 bone) {
			const size_t index = static_cast<size_t>(bone);
			return index < skeleton.restPose.size() ? skeleton.restPose[index] : BoneTransform{};
		}

		u32 IntervalRuns(f32 from, f32 to, const AnimationClip& asset, AnimationImpl::ClipSegment* out, bool& warned,
						 std::string_view owner) {
			bool truncated = false;
			const u32 runs = AnimationImpl::SplitInterval(from, to, asset.length, asset.loop, out,
														  AnimationImpl::ANIMATION_MAX_CLIP_RUNS, &truncated);
			if (truncated && !warned) {
				warned = true;
				SLT_LOG_WARN("Animation", "Animator on '{}': clip '{}' wrapped more than {} times in one frame (oldest events + root motion dropped)",
							 owner, asset.virtualPath, AnimationImpl::ANIMATION_MAX_CLIP_RUNS);
			}
			return runs;
		}

		void PatchChannel(BoneTransform& transform, const AnimationClip::Track& track, const Vec4& value) {
			switch (track.kind) {
			case AnimationTrackKind::BonePosition:
				transform.position = Vec3(value.x, value.y, value.z);
				break;
			case AnimationTrackKind::BoneRotation:
				transform.rotation = Quat(value.x, value.y, value.z, value.w);
				break;
			case AnimationTrackKind::BoneScale:
				transform.scale = Vec3(value.x, value.y, value.z);
				break;
			default:
				break;
			}
		}

		BoneTransform SampleChannels(const AnimationClip& asset, i32 position, i32 rotation, f32 at) {
			BoneTransform out;
			const i32 channels[2] = {position, rotation};
			for (i32 track : channels) {
				if (track < 0 || static_cast<size_t>(track) >= asset.tracks.size()) {
					continue;
				}
				const AnimationClip::Track& curve = asset.tracks[static_cast<size_t>(track)];
				PatchChannel(out, curve, AnimationImpl::SampleTrack(curve, at));
			}
			return out;
		}

	} // anonymous namespace

	struct Animator::Transition {
		Vector<AnimationImpl::InertialBone> offsets{GetMemoryResource(MemTag::Scene)};
		f32 elapsed = 0.0f;
		f32 duration = 0.0f;

		// bones must ascend between calls sharing a cursor
		const AnimationImpl::InertialBone* Find(i16 bone, size_t& cursor) const {
			while (cursor < offsets.size() && offsets[cursor].bone < bone) {
				++cursor;
			}
			return cursor < offsets.size() && offsets[cursor].bone == bone ? &offsets[cursor] : nullptr;
		}
	};

	struct Animator::Retargeting {
		Handle<RetargetProfile> source;
		Handle<RetargetProfile> target;

		AnimationImpl::RetargetMap map;

		Vector<BoneTransform> sourcePose{GetMemoryResource(MemTag::Scene)};
		Vector<BoneTransform> targetPose{GetMemoryResource(MemTag::Scene)};

		u64 builtSource = 0;
		u64 builtTarget = 0;
		u64 builtRig = 0;

		bool valid = false;

		bool warned = false;
	};

	Animator::~Animator() {
		EndTransition();
		Delete(_retarget);
		_retarget = nullptr;
		for (AnimationLayer* layer : _layers) {
			Delete(layer);
		}
		_layers.clear();
	}

	void Animator::OnEnable() {
		AnimationImpl::RegisterAnimator(Handle<Animator>(this));
	}

	void Animator::OnDisable() {
		AnimationImpl::UnregisterAnimator(Handle<Animator>(this));

		for (AnimationLayer* layer : _layers) {
			layer->ReleaseBindings();
			layer->_active = false;
			layer->ClearShown();
		}
		_foldStale = true;
		EndTransition();

		_rootAnchored = false;
		_rootBone = -1;
		_rootDelta = {};
	}

	AnimationLayer& Animator::EnsureBaseLayer() {
		if (_layers.empty()) {
			_layers.push_back(New<AnimationLayer>(MemTag::Scene));
		}
		return *_layers[0];
	}

	i32 Animator::AddLayer() {
		EnsureBaseLayer();
		_layers.push_back(New<AnimationLayer>(MemTag::Scene));
		return static_cast<i32>(_layers.size()) - 1;
	}

	AnimationLayer* Animator::GetLayer(i32 index) {
		return index >= 0 && static_cast<size_t>(index) < _layers.size() ? _layers[static_cast<size_t>(index)] : nullptr;
	}

	const AnimationLayer* Animator::GetLayer(i32 index) const {
		return index >= 0 && static_cast<size_t>(index) < _layers.size() ? _layers[static_cast<size_t>(index)] : nullptr;
	}

	bool Animator::RemoveLayer(i32 index) {
		if (index <= 0 || static_cast<size_t>(index) >= _layers.size()) {
			return false;
		}
		Delete(_layers[static_cast<size_t>(index)]);
		_layers.erase(_layers.begin() + index);
		_foldStale = true;
		return true;
	}

	PlayHandle Animator::Play(Handle<AnimationClip> what, f32 fade, i32 layerIndex) {
		AnimationLayer::Motion motion;
		motion.clip = what;
		return PlayBlend(&motion, 1, fade, layerIndex);
	}

	PlayHandle Animator::PlayBlend(const AnimationLayer::Motion* motions, u32 count, f32 fade, i32 layerIndex) {
		EnsureBaseLayer();
		AnimationLayer* target = GetLayer(layerIndex);
		if (!target) {
			SLT_LOG_WARN("Animation", "Play on layer {} of an animator with {} layer(s) (ignored)", layerIndex, _layers.size());
			return {};
		}
		AnimationLayer& layer = *target;

		const AnimationSettings& settings = AnimationImpl::GetSettings();
		const f32 duration = fade < 0.0f ? settings.defaultTransitionDuration : fade;
		if (layer._shown && !layer._fadeValid) {
			layer._fadeMotions = std::move(layer._motions);
		}
		layer._fadeValid = true;
		layer._fadeDuration = duration > 0.0f && ShowsPose() ? duration : 0.0f;

		layer.SetMotions(motions, count);
		layer._normalized = 0.0f;
		layer._playing = layer.GetClip().IsValid();

		++layer._playId;

		layer.ReleaseBindings();
		if (layerIndex == 0) {
			_clip = layer.GetClip();
		}
		return layer._playing ? PlayHandle(Handle<Animator>(this), layerIndex, layer._playId) : PlayHandle();
	}

	void Animator::Stop() {
		for (AnimationLayer* layer : _layers) {
			layer->Stop();
		}
	}

	bool Animator::IsPlaying() const {
		for (const AnimationLayer* layer : _layers) {
			if (layer->IsPlaying()) {
				return true;
			}
		}
		return false;
	}

	f32 Animator::GetTime() const { return _layers.empty() ? 0.0f : _layers[0]->GetTime(); }

	void Animator::SetTime(f32 seconds) {
		if (!_layers.empty()) {
			_layers[0]->SetTime(seconds);
		}
	}

	u32 Animator::GetBoundTrackCount() const {
		u32 total = 0;
		for (const AnimationLayer* layer : _layers) {
			total += layer->GetBoundTrackCount();
		}
		return total;
	}

	Handle<Skeleton> Animator::GetSkeleton() const {
		SceneObject* owner = GetOwner().Get();
		if (!owner) {
			return {};
		}
		return owner->GetComponent<Skeleton>();
	}

	void Animator::DropPoseSpace() {
		for (AnimationLayer* layer : _layers) {
			layer->ReleaseBindings();
			layer->ClearShown();
		}
		_foldBones.clear();
		EndTransition();
		_rootAnchored = false;
		_rootBone = -1;
		_rootDelta = {};
	}

	void Animator::SetRetarget(Handle<RetargetProfile> source, Handle<RetargetProfile> target) {
		if (!source.IsValid() || !target.IsValid()) {
			ClearRetarget();
			return;
		}
		if (!_retarget) {
			_retarget = New<Retargeting>(MemTag::Scene);
		}
		_retarget->source = source;
		_retarget->target = target;
		_retarget->valid = false;
		_retarget->warned = false;
		_retarget->builtSource = 0;
		_retarget->builtTarget = 0;
		_retarget->builtRig = 0;
		DropPoseSpace();
	}

	void Animator::ClearRetarget() {
		if (!_retarget) {
			return;
		}
		Delete(_retarget);
		_retarget = nullptr;
		DropPoseSpace();
	}

	bool Animator::IsRetargeting() const {
		return _retarget != nullptr && _retarget->valid;
	}

	bool Animator::EnsureRetargetMap(const SkeletonAsset* rig) {
		if (!_retarget) {
			return false;
		}
		const RetargetProfile* source = _retarget->source.Get();
		const RetargetProfile* target = _retarget->target.Get();
		if (!source || !target || !rig) {
			_retarget->valid = false;
			return false;
		}

		const u64 rigId = rig->GetInstanceId();
		if (_retarget->builtSource == _retarget->source.GetInstanceId() &&
			_retarget->builtTarget == _retarget->target.GetInstanceId() && _retarget->builtRig == rigId) {
			return _retarget->valid;
		}
		_retarget->builtSource = _retarget->source.GetInstanceId();
		_retarget->builtTarget = _retarget->target.GetInstanceId();
		_retarget->builtRig = rigId;
		_retarget->valid = false;

		DropPoseSpace();

		if (target->skeleton.Get() != rig) {
			if (!_retarget->warned) {
				_retarget->warned = true;
				SLT_LOG_WARN("Animation", "Animator on '{}': the retarget target profile '{}' doesn't use this object's skeleton (retarget off)",
							 GetOwner().IsValid() ? GetOwner()->name : str("<detached>"), target->virtualPath);
			}
			return false;
		}
		if (!AnimationImpl::BuildRetargetMap(*source, *target, _retarget->map,
											 AnimationImpl::RetargetSides::AsAuthored)) {
			return false;
		}

		const SkeletonAsset* sourceRig = source->skeleton.Get();
		_retarget->sourcePose.assign(sourceRig->parents.size(), BoneTransform{});
		_retarget->targetPose.assign(rig->parents.size(), BoneTransform{});
		_retarget->valid = true;
		_retarget->warned = false;
		return true;
	}

	const SkeletonAsset* Animator::PoseSkeleton(const SkeletonAsset* rig) const {
		if (_retarget && _retarget->valid) {
			return _retarget->source.Get()->skeleton.Get();
		}
		return rig;
	}

	BoneTransform Animator::PoseSeed(const SkeletonAsset& skeleton, i16 bone) const {
		if (_retarget && _retarget->valid) {
			const std::span<const BoneTransform> reference = _retarget->source.Get()->GetReferencePose();
			const size_t index = static_cast<size_t>(bone);
			return index < reference.size() ? reference[index] : BoneTransform{};
		}
		return RestPose(skeleton, bone);
	}

	void Animator::AdoptAuthoredClip() {
		AnimationLayer& base = EnsureBaseLayer();
		if (base.GetClip().GetInstanceId() == _clip.GetInstanceId()) {
			return;
		}
		AnimationLayer::Motion motion;
		motion.clip = _clip;
		base.SetMotions(&motion, 1);
		base.ReleaseBindings();
		_foldStale = true;
	}

	bool Animator::ShowsPose() const {
		return std::any_of(_layers.begin(), _layers.end(), [](const AnimationLayer* layer) { return layer->_shown; });
	}

	void Animator::CollectFoldBones() {
		for (const AnimationLayer* layer : _layers) {
			if (layer->_active) {
				for (const AnimationLayer::MotionSlot& slot : layer->_motions) {
					for (const AnimationLayer::BoneBinding& row : slot.bones) {
						_foldBones.push_back(row.bone);
					}
				}
			}
		}
		if (_transition) {
			for (const AnimationImpl::InertialBone& offset : _transition->offsets) {
				_foldBones.push_back(offset.bone);
			}
		}
		std::sort(_foldBones.begin(), _foldBones.end());
		_foldBones.erase(std::unique(_foldBones.begin(), _foldBones.end()), _foldBones.end());
	}

	void Animator::EndTransition() {
		if (_transition) {
			Delete(_transition);
			_transition = nullptr;
		}
	}

	f32 Animator::LayerShare(size_t index, i16 bone) const {
		f32 share = 0.0f;
		for (size_t at = index; at < _layers.size(); ++at) {
			const AnimationLayer& layer = *_layers[at];
			const bool covers = layer.blend == AnimationBlendMode::Override && layer.Moves(bone);
			const f32 weight = covers ? layer.WeightForBone(bone) : 0.0f;
			share = at == index ? weight : share * (1.0f - weight);
		}
		return share;
	}

	void Animator::SnapTransition(size_t layerIndex) {
		if (!_transition) {
			return;
		}
		for (AnimationImpl::InertialBone& offset : _transition->offsets) {
			AnimationImpl::ScaleInertialBone(offset, 1.0f - LayerShare(layerIndex, offset.bone));
		}
	}

	void Animator::Evaluate(f32 deltaTime) {
		AdoptAuthoredClip();

		Handle<SceneObject> self = GetOwner();
		Skeleton* rig = GetSkeleton().Get();
		SkeletonAsset* rigSkeleton = rig ? rig->GetSkeleton().Get() : nullptr;

		const bool retargeting = EnsureRetargetMap(rigSkeleton);
		const SkeletonAsset* skeleton = PoseSkeleton(rigSkeleton);

		const bool ticking = Math::IsFinite(deltaTime);
		if (_transition && ticking) {
			_transition->elapsed += deltaTime;
		}

		bool reshaped = _foldStale;
		_foldStale = false;
		for (size_t index = 0; index < _layers.size(); ++index) {
			AnimationLayer& layer = *_layers[index];

			if (!layer.IsPlaying() && _playAutomatically && layer._playId == 0 && layer.GetClip().IsValid()) {
				Play(layer.GetClip(), 0.0f, static_cast<i32>(index));
			}

			if (layer.NeedsRebind()) {
				layer.Rebind(self, skeleton, static_cast<i32>(index));
				reshaped = true;
			}

			layer._prevNormalized = layer._normalized;

			AnimationLayer::RefreshShares(layer._motions);

			const i32 dominant = layer.DominantMotion();
			const AnimationClip* asset = dominant >= 0 ? layer._motions[static_cast<size_t>(dominant)].motion.clip.Get() : nullptr;
			layer._active = layer._playId != 0 && asset != nullptr;
			if (!layer._active || !layer.IsPlaying()) {
				continue;
			}
			const f32 rate = _speed * layer.speed;
			const f32 cycle = AnimationLayer::CycleOf(layer._motions);
			if (ticking && cycle > 0.0f) {
				layer._normalized += deltaTime * rate / cycle;
			}
			if (asset->loop == AnimationLoopMode::None && cycle > 0.0f) {
				if (layer._normalized >= 1.0f) {
					layer._normalized = 1.0f;
					layer._playing = false;
				} else if (layer._normalized <= 0.0f && rate < 0.0f) {
					layer._normalized = 0.0f;
					layer._playing = false;
				}
			}
		}

		ShownRoot shownRoot;
		if (_rootAnchored) {
			shownRoot = {_rootBone, _rootAnchor};
		}
		const i16 rootBone = RootMotionBone(skeleton);
		if (rootBone < 0) {
			_rootAnchored = false;
			_rootBone = -1;
			_rootDelta = {};
		} else {
			if (!_rootAnchored || _rootBone != rootBone) {
				_rootAnchor = PoseSeed(*skeleton, rootBone);
				FoldBone(_rootAnchor, rootBone, false, ticking ? deltaTime : 0.0f);
				_rootAnchored = true;
				_rootBone = rootBone;
			}
			AccumulateRootMotion(rootBone);
		}

		f32 fade = 0.0f;
		for (size_t index = 0; index < _layers.size(); ++index) {
			AnimationLayer& layer = *_layers[index];
			if (!layer._fadeValid) {
				continue;
			}
			reshaped = true;
			fade = Math::Max(fade, layer._fadeDuration);
			if (!(layer._fadeDuration > 0.0f)) {
				layer._fadeValid = false;
				SnapTransition(index);
			}
		}
		if (reshaped) {
			CollectFoldBones();
		}
		if (fade > 0.0f) {
			CaptureTransition(skeleton, retargeting ? nullptr : rig, shownRoot, fade, deltaTime);
		}
		for (AnimationLayer* layer : _layers) {
			layer->MarkShown(_speed);
		}
		if (_transition && _transition->elapsed >= _transition->duration) {
			EndTransition();
			reshaped = true;
		}

		if (retargeting) {
			const std::span<const BoneTransform> reference = _retarget->source.Get()->GetReferencePose();
			_retarget->sourcePose.assign(reference.begin(), reference.end());
			_retarget->sourcePose.resize(skeleton->parents.size());
		}
		if (skeleton && (rig || retargeting)) {
			size_t offsetCursor = 0;
			for (i16 bone : _foldBones) {
				BoneTransform folded = PoseBone(*skeleton, bone, 0.0f);
				if (const AnimationImpl::InertialBone* offset = _transition ? _transition->Find(bone, offsetCursor) : nullptr) {
					folded = AnimationImpl::ApplyInertialBone(folded, *offset, _transition->elapsed);
				}
				if (retargeting) {
					_retarget->sourcePose[static_cast<size_t>(bone)] = folded;
				} else {
					rig->SetBoneLocalPose(static_cast<u32>(bone), folded);
				}
			}
		}
		if (reshaped) {
			// after write loop (or released bones freeze in a crappy mid-pose)
			_foldBones.clear();
			CollectFoldBones();
		}
		if (retargeting && rig) {
			AnimationImpl::SolveRetargetPose(_retarget->map, *_retarget->source.Get(), *_retarget->target.Get(),
											 std::span<const BoneTransform>(_retarget->sourcePose.data(), _retarget->sourcePose.size()),
											 std::span<BoneTransform>(_retarget->targetPose.data(), _retarget->targetPose.size()));
			for (size_t bone = 0; bone < _retarget->targetPose.size(); ++bone) {
				if (_retarget->map.bones[bone].sourceA >= 0) {
					rig->SetBoneLocalPose(static_cast<u32>(bone), _retarget->targetPose[bone]);
				}
			}
		}

		if (_applyRootMotion && _rootAnchored) {
			if (SceneObject* owner = self.Get()) {
				const Vec3 scaled = owner->GetLocalScale() * _rootDelta.position;
				owner->SetLocalPosition(owner->GetLocalPosition() + owner->GetLocalRotation() * scaled);
				owner->SetLocalRotation((owner->GetLocalRotation() * _rootDelta.rotation).Normalized());
			}
		}

		WriteProperties(*_layers[0]);

		if (rig) {
			rig->UpdatePose();
		}

		Vector<PendingSignal> pending{GetMemoryResource(MemTag::Scene)};
		for (size_t index = 0; index < _layers.size(); ++index) {
			AnimationLayer& layer = *_layers[index];
			const i32 dominant = layer.DominantMotion();
			if (dominant < 0 || layer._motions[static_cast<size_t>(dominant)].events.empty()) {
				continue;
			}
			const AnimationClip* asset = layer._motions[static_cast<size_t>(dominant)].motion.clip.Get();
			const bool closeEnd = asset != nullptr && asset->loop == AnimationLoopMode::None && !layer._playing;
			CollectSignals(layer, static_cast<i32>(index), closeEnd, pending);
		}
		if (!pending.empty()) {
			Handle<Animator> alive(this);
			for (const PendingSignal& signal : pending) {
				if (!alive.Get()) {
					break;
				}
				if (signal.kind == AnimationTrackKind::Audio) {
					AssetCue cue;
					cue.asset = signal.cue;
					cue.object = signal.object;
					cue.volume = signal.event.value.x;
					AssetCues::Cue(cue);
					continue;
				}
				if (signal.kind == AnimationTrackKind::Event) {
					for (size_t at = 0; at < _subscribers.size(); ++at) {
						AnimationEventFn fn = _subscribers[at].fn;
						void* user = _subscribers[at].user;
						if (fn) {
							fn(signal.event, user);
						}
						if (!alive.Get()) {
							break;
						}
					}
					continue;
				}
				SceneObject* object = signal.object.Get();
				if (!object) {
					continue;
				}
				Component* component = signal.component.Get();
				if (signal.component.GetInstanceId() != 0 && !component) {
					continue;
				}
				void* instance = component ? static_cast<void*>(component) : static_cast<void*>(object);
				const TypeInfo* type = component ? component->GetType() : SceneObject::GetReflectType();
				AnimationImpl::CallAnimatedMethod(instance, type, signal.event.name);
			}
		}
	}

	bool Animator::FoldBone(BoneTransform& pose, i16 bone, bool shown, f32 back) const {
		bool moved = false;
		for (const AnimationLayer* layerPtr : _layers) {
			const AnimationLayer& layer = *layerPtr;

			const bool outgoing = shown && layer._fadeValid;
			const Vector<AnimationLayer::MotionSlot>& slots = outgoing ? layer._fadeMotions : layer._motions;
			if (slots.empty() || (!outgoing && !layer._active)) {
				continue;
			}
			const f32 weight = layer.MaskWeight(outgoing ? layer._shownWeight : layer.weight, bone);
			if (!(weight > 0.0f)) {
				continue;
			}
			f32 normalized = outgoing ? layer._shownNormalized : layer._normalized;
			if (back != 0.0f) {
				const f32 cycle = AnimationLayer::CycleOf(slots);
				if (cycle > 0.0f) {
					normalized -= back * (outgoing ? layer._shownRate : _speed * layer.speed) / cycle;
				}
			}
			const bool additive = layer.blend == AnimationBlendMode::Additive;

			BoneTransform motionPose = pose;
			BoneTransform motionReference = pose;
			f32 running = 0.0f;
			bool touched = false;
			for (const AnimationLayer::MotionSlot& slot : slots) {
				const AnimationClip* asset = slot.motion.clip.Get();
				if (!asset) {
					continue;
				}
				const AnimationLayer::BoneBinding* row = AnimationLayer::FindRow(slot.bones, bone);
				if (!row) {
					continue;
				}
				const f32 share = slot.share;
				if (!(share > 0.0f)) {
					continue;
				}
				running += share;

				BoneTransform sampled = pose;
				BoneTransform reference = pose;
				const f32 at = SampleAt(*asset, slot.motion.speed, normalized);
				const i32 channels[3] = {row->position, row->rotation, row->scale};
				const f32 referenceAt =
					additive ? AnimationImpl::WrapTime(asset->additiveReferenceTime, asset->length, AnimationLoopMode::None)
							 : 0.0f;
				for (i32 track : channels) {
					if (track < 0 || static_cast<size_t>(track) >= asset->tracks.size()) {
						continue;
					}
					const AnimationClip::Track& curve = asset->tracks[static_cast<size_t>(track)];
					PatchChannel(sampled, curve, AnimationImpl::SampleTrack(curve, at));
					if (additive) {
						PatchChannel(reference, curve, AnimationImpl::SampleTrack(curve, referenceAt));
					}
				}
				if (!touched) {
					motionPose = sampled;
					motionReference = reference;
				} else {
					const f32 step = share / running;
					motionPose = AnimationImpl::BlendBone(motionPose, sampled, step);
					if (additive) {
						motionReference = AnimationImpl::BlendBone(motionReference, reference, step);
					}
				}
				touched = true;
			}
			if (!touched) {
				continue;
			}
			pose = additive ? AnimationImpl::AddBone(pose, motionPose, motionReference, weight)
							: AnimationImpl::BlendBone(pose, motionPose, weight);
			moved = true;
		}
		return moved;
	}

	BoneTransform Animator::PoseBone(const SkeletonAsset& skeleton, i16 bone, f32 back) const {
		if (_rootAnchored && bone == _rootBone) {
			return _rootAnchor;
		}
		BoneTransform pose = PoseSeed(skeleton, bone);
		FoldBone(pose, bone, false, back);
		return pose;
	}

	void Animator::CaptureTransition(const SkeletonAsset* skeleton, const Skeleton* rig, const ShownRoot& shownRoot, f32 duration,
									 f32 deltaTime) {
		if (!skeleton || _foldBones.empty()) {
			EndTransition();
			return;
		}
		const f32 step = deltaTime > 0.0f && Math::IsFinite(deltaTime) ? deltaTime : CAPTURE_FALLBACK_STEP;
		for (AnimationLayer* layer : _layers) {
			const f32 cycle = layer->_fadeValid ? AnimationLayer::CycleOf(layer->_fadeMotions) : 0.0f;
			if (cycle > 0.0f && Math::IsFinite(deltaTime)) {
				layer->_shownNormalized += deltaTime * layer->_shownRate / cycle;
			}
		}

		const std::span<const BoneTransform> posed = rig ? rig->GetLocalPose() : std::span<const BoneTransform>();
		Transition* transition = New<Transition>(MemTag::Scene);
		transition->duration = duration;
		size_t cursor = 0;
		for (i16 bone : _foldBones) {
			const AnimationImpl::InertialBone* running = _transition ? _transition->Find(bone, cursor) : nullptr;
			BoneTransform source = PoseSeed(*skeleton, bone);
			BoneTransform sourcePrev = source;
			if (bone == shownRoot.bone) {
				source = sourcePrev = shownRoot.pose;
			} else if (FoldBone(source, bone, true, 0.0f)) {
				FoldBone(sourcePrev, bone, true, step);
			} else if (!running && static_cast<size_t>(bone) < posed.size()) {
				source = sourcePrev = posed[static_cast<size_t>(bone)];
			}
			if (running) {
				source = AnimationImpl::ApplyInertialBone(source, *running, _transition->elapsed);
				sourcePrev = AnimationImpl::ApplyInertialBone(sourcePrev, *running, _transition->elapsed - step);
			}

			const BoneTransform target = PoseBone(*skeleton, bone, 0.0f);
			const BoneTransform targetPrev = PoseBone(*skeleton, bone, step);

			AnimationImpl::InertialBone offset;
			offset.bone = bone;
			if (AnimationImpl::CaptureInertialBone(source, target, sourcePrev, targetPrev, step, duration, offset)) {
				transition->offsets.push_back(offset);
			}
		}
		EndTransition();
		if (transition->offsets.empty()) {
			Delete(transition);
			return;
		}
		_transition = transition;
	}

	void Animator::WriteProperties(AnimationLayer& layer) {
		if (layer._motions.empty()) {
			return;
		}
		const AnimationLayer::MotionSlot& slot = layer._motions[0];
		const AnimationClip* asset = slot.motion.clip.Get();
		if (!layer._active || !asset || (layer._properties.empty() && layer._blendShapes.empty())) {
			return;
		}
		const f32 at = SampleAt(*asset, slot.motion.speed, layer._normalized);

		for (const AnimationLayer::BlendShapeBinding& binding : layer._blendShapes) {
			if (binding.track < 0 || static_cast<size_t>(binding.track) >= asset->tracks.size()) {
				continue;
			}
			SkinnedMeshRenderer* renderer = binding.renderer.Get();
			if (!renderer) {
				continue;
			}
			const AnimationClip::Track& track = asset->tracks[static_cast<size_t>(binding.track)];
			renderer->SetBlendShapeWeight(static_cast<u32>(binding.shape), AnimationImpl::SampleTrack(track, at).x);
		}

		if (layer._properties.empty()) {
			return;
		}

		for (AnimationLayer::PropertyBinding& binding : layer._properties) {
			if (binding.track < 0 || static_cast<size_t>(binding.track) >= asset->tracks.size()) {
				continue;
			}
			const AnimationClip::Track& track = asset->tracks[static_cast<size_t>(binding.track)];
			const Vec4 value = AnimationImpl::SampleTrack(track, at);

			SceneObject* object = binding.object.Get();
			if (!object) {
				continue;
			}
			Component* component = binding.component.Get();
			if (binding.component.GetInstanceId() != 0 && !component) {
				continue;
			}
			const FieldInfo* field = binding.field.Resolve();
			if (!field) {
				continue;
			}
			void* instance = component ? static_cast<void*>(component) : static_cast<void*>(object);
			if (AnimationImpl::WriteAnimatedField(instance, field, value, track.component) && !component) {
				object->NotifyLocalTransformWritten();
			}
		}
	}

	u32 Animator::Subscribe(AnimationEventFn fn, void* user) {
		if (!fn) {
			return 0;
		}
		EventSubscriber entry;
		entry.token = _nextSubscriberToken++;
		entry.fn = fn;
		entry.user = user;
		_subscribers.push_back(entry);
		return entry.token;
	}

	bool Animator::Unsubscribe(u32 token) {
		if (token == 0) {
			return false;
		}
		auto found = std::find_if(_subscribers.begin(), _subscribers.end(),
								  [token](const EventSubscriber& entry) { return entry.token == token; });
		if (found == _subscribers.end()) {
			return false;
		}
		_subscribers.erase(found);
		return true;
	}

	void Animator::CollectSignals(AnimationLayer& layer, i32 layerIndex, bool closeEnd, Vector<PendingSignal>& out) {
		const i32 dominant = layer.DominantMotion();
		if (dominant < 0 || !layer._active) {
			return;
		}
		const AnimationLayer::MotionSlot& slot = layer._motions[static_cast<size_t>(dominant)];
		const AnimationClip* asset = slot.motion.clip.Get();
		if (!asset) {
			return;
		}
		const f32 speed = slot.motion.speed;
		AnimationImpl::ClipSegment runs[AnimationImpl::ANIMATION_MAX_CLIP_RUNS];
		const u32 count = IntervalRuns(ClipTime(*asset, speed, layer._prevNormalized), ClipTime(*asset, speed, layer._normalized),
									   *asset, runs, layer._intervalWarned, GetOwner().IsValid() ? GetOwner()->name : str("<detached>"));

		for (u32 index = 0; index < count; ++index) {
			const AnimationImpl::ClipSegment& run = runs[index];
			const bool forward = run.end > run.begin;
			const bool inclusive = closeEnd && index + 1 == count;
			const size_t first = out.size();

			for (const AnimationLayer::EventBinding& binding : slot.events) {
				if (binding.track < 0 || static_cast<size_t>(binding.track) >= asset->tracks.size()) {
					continue;
				}
				const AnimationClip::Track& track = asset->tracks[static_cast<size_t>(binding.track)];
				for (size_t key = 0; key < track.times.size(); ++key) {
					const f32 at = track.times[key];
					const bool inside = forward ? (at >= run.begin && (inclusive ? at <= run.end : at < run.end))
												: (at <= run.begin && (inclusive ? at >= run.end : at > run.end));
					if (!inside) {
						continue;
					}
					PendingSignal signal;
					signal.event.name = StringHash(track.name);
					signal.event.clip = slot.motion.clip;
					signal.event.layer = layerIndex;
					signal.event.time = at;
					signal.event.value = key < track.values.size() ? track.values[key] : Vec4{};
					signal.kind = track.kind;
					signal.object = binding.object;
					signal.component = binding.component;
					if (track.kind == AnimationTrackKind::Audio) {
						const Guid guid = key < track.assets.size() ? track.assets[key] : Guid{};
						signal.cue = Handle<Asset>(guid.IsValid() ? AssetDatabase::FindLoadedByGuid(guid) : nullptr);
					}
					out.push_back(signal);
				}
			}

			std::stable_sort(out.begin() + static_cast<ptrdiff_t>(first), out.end(),
							 [forward](const PendingSignal& a, const PendingSignal& b) {
								 return forward ? a.event.time < b.event.time : a.event.time > b.event.time;
							 });
		}
	}

	i16 Animator::RootMotionBone(const SkeletonAsset* skeleton) const {
		if (!skeleton || _layers.empty()) {
			return -1;
		}
		const AnimationLayer& base = *_layers[0];
		const i32 dominant = base.DominantMotion();
		const AnimationClip* asset = dominant >= 0 ? base._motions[static_cast<size_t>(dominant)].motion.clip.Get() : nullptr;
		if (!asset || !base._active || asset->bakeRootMotionIntoPose) {
			return -1;
		}
		for (size_t bone = 0; bone < skeleton->parents.size(); ++bone) {
			if (skeleton->parents[bone] < 0) {
				return static_cast<i16>(bone);
			}
		}
		return -1;
	}

	void Animator::AccumulateRootMotion(i16 bone) {
		BoneTransform folded;

		for (AnimationLayer* layerPtr : _layers) {
			AnimationLayer& layer = *layerPtr;
			if (!layer._active) {
				continue;
			}
			const f32 weight = layer.WeightForBone(bone);
			if (!(weight > 0.0f)) {
				continue;
			}

			BoneTransform travelled;
			f32 running = 0.0f;
			bool touched = false;
			for (size_t motionIndex = 0; motionIndex < layer._motions.size(); ++motionIndex) {
				const AnimationLayer::MotionSlot& slot = layer._motions[motionIndex];
				const AnimationClip* asset = slot.motion.clip.Get();
				if (!asset) {
					continue;
				}
				const AnimationLayer::BoneBinding* row = AnimationLayer::FindRow(slot.bones, bone);
				if (!row) {
					continue;
				}
				const f32 share = slot.share;
				if (!(share > 0.0f)) {
					continue;
				}
				running += share;

				AnimationImpl::ClipSegment runs[AnimationImpl::ANIMATION_MAX_CLIP_RUNS];
				const f32 speed = slot.motion.speed;
				const u32 count = IntervalRuns(ClipTime(*asset, speed, layer._prevNormalized),
											   ClipTime(*asset, speed, layer._normalized), *asset, runs,
											   layer._intervalWarned,
											   GetOwner().IsValid() ? GetOwner()->name : str("<detached>"));
				BoneTransform own;
				for (u32 index = 0; index < count; ++index) {
					const BoneTransform begin = SampleChannels(*asset, row->position, row->rotation, runs[index].begin);
					const BoneTransform end = SampleChannels(*asset, row->position, row->rotation, runs[index].end);
					own = AnimationImpl::ComposeDelta(own, AnimationImpl::DeltaBetween(begin, end));
				}
				travelled = touched ? AnimationImpl::BlendBone(travelled, own, share / running) : own;
				touched = true;
			}
			if (!touched) {
				continue;
			}

			folded = layer.blend == AnimationBlendMode::Additive
						 ? AnimationImpl::ComposeDelta(folded, AnimationImpl::ScaleDelta(travelled, weight))
						 : AnimationImpl::BlendBone(folded, travelled, weight);
		}

		if (_retarget && _retarget->valid) {
			const RetargetProfile& source = *_retarget->source.Get();
			const RetargetProfile& target = *_retarget->target.Get();
			_rootDelta = AnimationImpl::ConjugateDelta(
				AnimationImpl::SolveRetargetRoot(_retarget->map, source, target, _rootAnchor),
				AnimationImpl::SolveRetargetRootDelta(_retarget->map, source, target, folded));
			return;
		}

		_rootDelta = AnimationImpl::ConjugateDelta(_rootAnchor, folded);
	}

	const AnimationLayer* PlayHandle::Resolve() const {
		const Animator* animator = _animator.Get();
		if (!animator || _id == 0) {
			return nullptr;
		}
		const AnimationLayer* layer = animator->GetLayer(_layer);
		return layer && layer->_playId == _id ? layer : nullptr;
	}

	AnimationLayer* PlayHandle::ResolveMutable() const {
		Animator* animator = _animator.Get();
		if (!animator || _id == 0) {
			return nullptr;
		}
		AnimationLayer* layer = animator->GetLayer(_layer);
		return layer && layer->_playId == _id ? layer : nullptr;
	}

	bool PlayHandle::IsValid() const {
		const AnimationLayer* layer = Resolve();
		return layer != nullptr && layer->IsPlaying();
	}

	Handle<AnimationClip> PlayHandle::GetClip() const {
		const AnimationLayer* layer = Resolve();
		return layer ? layer->GetClip() : Handle<AnimationClip>();
	}

	f32 PlayHandle::GetTime() const {
		const AnimationLayer* layer = Resolve();
		return layer ? layer->GetTime() : 0.0f;
	}

	void PlayHandle::SetTime(f32 seconds) {
		if (AnimationLayer* layer = ResolveMutable()) {
			layer->SetTime(seconds);
		}
	}

	f32 PlayHandle::GetSpeed() const {
		const AnimationLayer* layer = Resolve();
		return layer ? layer->speed : 0.0f;
	}

	void PlayHandle::SetSpeed(f32 value) {
		if (AnimationLayer* layer = ResolveMutable()) {
			layer->speed = value;
		}
	}

	void PlayHandle::Stop() {
		if (AnimationLayer* layer = ResolveMutable()) {
			layer->Stop();
		}
	}

} // namespace Shalltear
