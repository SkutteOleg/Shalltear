#include "TestsPCH.h"

#include "Shalltear/Core/Frame/FrameStages.h"
#include "Shalltear/Core/Graphics/Skeleton.h"
#include "Shalltear/Core/Graphics/SkeletonAsset.h"
#include "Shalltear/Core/Math/MathUtil.h"
#include "Shalltear/Core/Math/Quat.h"
#include "Shalltear/Core/Module.h"
#include "Shalltear/Core/Module/ModuleAPI.h"
#include "Shalltear/Core/Reflection/TypeRegistry.h"
#include "Shalltear/Core/Scene.h"
#include "Shalltear/Core/Scene/SceneObject.h"
#include "Shalltear/Core/Settings.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>
#include <initializer_list>

#ifndef SHALLTEAR_SHARED
#include "PoseOps.h"

#include "Shalltear/Animation/AnimationClip.h"
#include "Shalltear/Animation/AnimationLayer.h"
#include "Shalltear/Animation/Animator.h"
#endif

using namespace Shalltear;

#ifndef SHALLTEAR_SHARED

SLT_DECLARE_LINKED_PACKAGE(Animation)

namespace {

	constexpr f32 FRAME_STEP = 0.02f;
	constexpr f32 FADE_TIME = 0.4f;
	constexpr u32 HIPS_BONE = 0;
	constexpr u32 CHEST_BONE = 1;
	constexpr u32 ARM_BONE = 2;
	constexpr f32 ARM_REST = 3.0f;

	struct BoneKey {
		const char* bone;
		f32 x = 0.0f;
		f32 degrees = 0.0f;
	};

	BoneTransform At(f32 x, f32 degrees = 0.0f) {
		BoneTransform out;
		out.position = Vec3(x, 0.0f, 0.0f);
		out.rotation = Quat::AngleAxis(degrees, Vec3::Up());
		return out;
	}

	::testing::AssertionResult SamePose(const BoneTransform& actual, const BoneTransform& expected) {
		const f32 distance = (actual.position - expected.position).Length();
		const f32 angle = Quat::Angle(actual.rotation, expected.rotation);
		if (distance < 2e-3f && angle < 0.1f) {
			return ::testing::AssertionSuccess();
		}
		return ::testing::AssertionFailure() << "x " << actual.position.x << " for " << expected.position.x << ", " << angle << " deg apart";
	}

	BoneTransform Carried(const BoneTransform& target, const BoneTransform& before, const BoneTransform& shown, f32 elapsed) {
		AnimationImpl::InertialBone offset;
		AnimationImpl::CaptureInertialBone(shown, target, before, target, FRAME_STEP, FADE_TIME, offset);
		return AnimationImpl::ApplyInertialBone(target, offset, elapsed);
	}

	void RunUpdate(f32 delta) {
		FrameTime clockState;
		clockState.fixedDeltaTime = FRAME_STEP;
		clockState.maximumDeltaTime = 1000.0f;
		Time::FrameScope clock{clockState};
		Time::BeginFrame(delta);

		FrameStageArgs args;
		FrameStages::Run(FrameStage::Update, args);
	}

	void RunFrames(i32 frames) {
		for (i32 frame = 0; frame < frames; ++frame) {
			RunUpdate(FRAME_STEP);
		}
	}

	void Play(Handle<Animator> animator, AnimationClip* clip, f32 fade, i32 layer = 0) {
		animator->Play(Handle<AnimationClip>(clip), fade, layer);
	}

	BoneTransform Shown(Handle<Animator> animator, u32 bone) { return animator->GetSkeleton()->GetLocalPose()[bone]; }

	class AnimationFadeFixture : public ::testing::Test {
	protected:
		std::filesystem::path _root;
		SettingsPaths _paths;
		Handle<Scene> _scene;
		char _token = 0;
		std::vector<Asset*> _owned;
		SkeletonAsset* _skeleton = nullptr;

		void SetUp() override {
			static std::atomic<u64> counter{0};
			u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
			_root = std::filesystem::temp_directory_path() /
					("shalltear_animation_fade_" + std::to_string(stamp) + "_" + std::to_string(counter.fetch_add(1)));
			std::filesystem::create_directories(_root);
			_paths.project = Path((_root / "ProjectSettings.ini").generic_string());
			_paths.user = Path((_root / "UserSettings.ini").generic_string());
			_paths.userProject = Path((_root / "UserProjectSettings.ini").generic_string());

			TypeRegistry::InitializePrimitives();
			Settings::Initialize(_paths);
			SceneSystem::Initialize();
			ModuleSystem::Initialize();
			SLT_CALL_LINKED_PACKAGE(Animation, &_token);

			_scene = SceneSystem::CreateScene("fade");
			ASSERT_TRUE(_scene.IsValid());

			_skeleton = New<SkeletonAsset>(MemTag::Asset);
			for (const char* name : {"Hips", "Chest", "Arm"}) {
				_skeleton->parents.push_back(static_cast<i16>(static_cast<i32>(_skeleton->boneNames.size()) - 1));
				_skeleton->boneNames.push_back(name);
				_skeleton->restPose.push_back(BoneTransform{});
			}
			_skeleton->restPose[ARM_BONE] = At(ARM_REST);
			_owned.push_back(_skeleton);
		}

		void TearDown() override {
			SceneSystem::Terminate();
			for (Asset* asset : _owned) {
				Delete(asset);
			}
			_owned.clear();
			FrameStages::UnregisterOwnedBy(&_token);
			ModuleSystem::Terminate();
			Settings::Terminate();
			std::error_code ec;
			std::filesystem::remove_all(_root, ec);
		}

		Handle<Animator> MakeCharacter() {
			Handle<SceneObject> object = SceneSystem::CreateObject("character", _scene);
			object->AddComponent<Skeleton>()->SetSkeleton(Handle<SkeletonAsset>(_skeleton));
			Handle<Animator> animator = object->AddComponent<Animator>();
			animator->SetApplyRootMotion(false);
			return animator;
		}

		AnimationClip* MakeClip(AnimationLoopMode loop) {
			AnimationClip* clip = New<AnimationClip>(MemTag::Asset);
			clip->virtualPath = "project://fade.clip";
			clip->length = 1.0f;
			clip->loop = loop;
			_owned.push_back(clip);
			return clip;
		}

		AnimationClip* MakeStill(std::initializer_list<BoneKey> bones) {
			AnimationClip* clip = MakeClip(AnimationLoopMode::Loop);
			for (const BoneKey& key : bones) {
				AnimationClip::Track position;
				position.kind = AnimationTrackKind::BonePosition;
				position.interp = AnimationInterpolation::Linear;
				position.name = str(key.bone);
				position.times.push_back(0.0f);
				position.values.push_back(Vec4(key.x, 0.0f, 0.0f, 0.0f));
				clip->tracks.push_back(std::move(position));

				const Quat turn = Quat::AngleAxis(key.degrees, Vec3::Up());
				AnimationClip::Track rotation;
				rotation.kind = AnimationTrackKind::BoneRotation;
				rotation.interp = AnimationInterpolation::Linear;
				rotation.name = str(key.bone);
				rotation.times.push_back(0.0f);
				rotation.values.push_back(Vec4(turn.x, turn.y, turn.z, turn.w));
				clip->tracks.push_back(std::move(rotation));
			}
			return clip;
		}

		AnimationClip* MakeRamp(const char* bone, f32 distance, AnimationLoopMode loop = AnimationLoopMode::Loop, f32 start = 0.0f) {
			AnimationClip* clip = MakeClip(loop);
			AnimationClip::Track position;
			position.kind = AnimationTrackKind::BonePosition;
			position.interp = AnimationInterpolation::Linear;
			position.name = str(bone);
			position.times.push_back(0.0f);
			position.values.push_back(Vec4(start, 0.0f, 0.0f, 0.0f));
			position.times.push_back(1.0f);
			position.values.push_back(Vec4(start + distance, 0.0f, 0.0f, 0.0f));
			clip->tracks.push_back(std::move(position));
			return clip;
		}
	};

} // anonymous namespace

TEST_F(AnimationFadeFixture, CutFadeContinuesFromShownPose) {
	AnimationClip* first = MakeStill({{"Chest", 10.0f, 90.0f}});
	AnimationClip* second = MakeStill({{"Chest", 0.0f, 0.0f}});
	AnimationClip* third = MakeStill({{"Chest", 4.0f, 30.0f}});

	for (const i32 frames : {1, 5, 12}) {
		Handle<Animator> whole = MakeCharacter();
		Handle<Animator> cut = MakeCharacter();
		for (Handle<Animator> who : {whole, cut}) {
			Play(who, first, 0.0f);
		}
		RunFrames(2);
		for (Handle<Animator> who : {whole, cut}) {
			Play(who, second, FADE_TIME);
		}
		RunFrames(frames);
		const BoneTransform before = Shown(whole, CHEST_BONE);

		Play(cut, third, FADE_TIME);
		RunFrames(1);
		const BoneTransform shown = Shown(whole, CHEST_BONE);
		EXPECT_TRUE(SamePose(Shown(cut, CHEST_BONE), shown)) << frames;

		RunFrames(1);
		EXPECT_TRUE(SamePose(Shown(cut, CHEST_BONE), Carried(At(4.0f, 30.0f), before, shown, FRAME_STEP))) << frames;

		RunFrames(25);
		EXPECT_FALSE(cut->IsTransitioning());
		EXPECT_TRUE(SamePose(Shown(cut, CHEST_BONE), At(4.0f, 30.0f))) << frames;
	}
}

TEST_F(AnimationFadeFixture, CutFadeBringsReleasedBonesToRest) {
	AnimationClip* first = MakeStill({{"Chest", 10.0f}, {"Arm", 10.0f, 90.0f}});
	AnimationClip* second = MakeStill({{"Chest", 0.0f}});
	AnimationClip* third = MakeStill({{"Chest", 4.0f}});

	Handle<Animator> whole = MakeCharacter();
	Handle<Animator> cut = MakeCharacter();
	for (Handle<Animator> who : {whole, cut}) {
		Play(who, first, 0.0f);
	}
	RunFrames(2);
	for (Handle<Animator> who : {whole, cut}) {
		Play(who, second, FADE_TIME);
	}
	RunFrames(5);

	Play(cut, third, FADE_TIME);
	RunFrames(1);
	ASSERT_GT(Shown(whole, ARM_BONE).position.x, ARM_REST + 1.0f);
	EXPECT_TRUE(SamePose(Shown(cut, ARM_BONE), Shown(whole, ARM_BONE)));

	RunFrames(25);
	EXPECT_FLOAT_EQ(Shown(cut, ARM_BONE).position.x, ARM_REST);
	EXPECT_TRUE(SamePose(Shown(cut, ARM_BONE), At(ARM_REST)));
}

TEST_F(AnimationFadeFixture, ReleasedBonesLandAtRest) {
	AnimationClip* chest = MakeStill({{"Chest", 1.0f}});
	AnimationClip* arm = MakeStill({{"Arm", 10.0f, 90.0f}});

	const std::function<void(Handle<Animator>)> releases[] = {
		[&](Handle<Animator> animator) { Play(animator, chest, 0.0f); },
		[&](Handle<Animator> animator) { animator->SetClip(Handle<AnimationClip>()); },
		[&](Handle<Animator> animator) {
			Play(animator, chest, 0.1f);
			RunFrames(1);
			RunUpdate(0.5f);
		},
		[&](Handle<Animator> animator) {
			animator->SetEnabled(false);
			RunFrames(1);
			Play(animator, chest, 0.0f);
			animator->SetEnabled(true);
		},
		[&](Handle<Animator> animator) {
			const i32 upper = animator->AddLayer();
			Play(animator, arm, 0.0f, upper);
			Play(animator, chest, 0.0f);
			RunFrames(2);
			EXPECT_FLOAT_EQ(Shown(animator, ARM_BONE).position.x, 10.0f);
			EXPECT_TRUE(animator->RemoveLayer(upper));
		},
	};
	for (size_t index = 0; index < std::size(releases); ++index) {
		Handle<Animator> animator = MakeCharacter();
		Play(animator, arm, 0.0f);
		RunFrames(2);
		ASSERT_FLOAT_EQ(Shown(animator, ARM_BONE).position.x, 10.0f);

		releases[index](animator);
		RunFrames(2);
		EXPECT_TRUE(SamePose(Shown(animator, ARM_BONE), At(ARM_REST))) << index;

		animator->GetSkeleton()->SetBoneLocalPose(ARM_BONE, At(7.0f));
		RunFrames(2);
		EXPECT_FLOAT_EQ(Shown(animator, ARM_BONE).position.x, 7.0f) << index;
	}
}

TEST_F(AnimationFadeFixture, HeldPoseFadesOut) {
	AnimationClip* swing = MakeRamp("Chest", 10.0f, AnimationLoopMode::None);
	AnimationClip* idle = MakeStill({{"Chest", 0.0f}});

	Handle<Animator> stopped = MakeCharacter();
	Handle<Animator> finished = MakeCharacter();
	Play(stopped, swing, 0.0f);
	Play(finished, swing, 0.0f);
	RunFrames(25);
	stopped->Stop();
	RunFrames(30);
	ASSERT_NEAR(Shown(stopped, CHEST_BONE).position.x, 5.0f, 1e-3f);
	ASSERT_NEAR(Shown(finished, CHEST_BONE).position.x, 10.0f, 1e-3f);

	for (Handle<Animator> who : {stopped, finished}) {
		ASSERT_FALSE(who->IsPlaying());
		const BoneTransform held = Shown(who, CHEST_BONE);
		Play(who, idle, FADE_TIME);
		RunFrames(1);
		EXPECT_TRUE(who->IsTransitioning());
		EXPECT_TRUE(SamePose(Shown(who, CHEST_BONE), held));

		RunFrames(1);
		EXPECT_TRUE(SamePose(Shown(who, CHEST_BONE), Carried(At(0.0f), held, held, FRAME_STEP)));
	}
}

TEST_F(AnimationFadeFixture, FadeKeepsShownClockRate) {
	AnimationClip* run = MakeRamp("Chest", 10.0f);
	AnimationClip* idle = MakeStill({{"Chest", 0.0f}});

	Handle<Animator> animator = MakeCharacter();
	Play(animator, run, 0.0f);
	animator->GetLayer(0)->speed = 2.0f;
	RunFrames(10);
	const BoneTransform before = Shown(animator, CHEST_BONE);
	ASSERT_NEAR(before.position.x, 4.0f, 1e-3f);

	animator->GetLayer(0)->speed = 0.5f;
	Play(animator, idle, FADE_TIME);
	RunFrames(1);
	const BoneTransform shown = Shown(animator, CHEST_BONE);
	EXPECT_TRUE(SamePose(shown, At(4.4f)));
	RunFrames(1);
	EXPECT_TRUE(SamePose(Shown(animator, CHEST_BONE), Carried(At(0.0f), before, shown, FRAME_STEP)));
}

TEST_F(AnimationFadeFixture, UpperLayerFadesInAndOut) {
	Handle<Animator> animator = MakeCharacter();
	Play(animator, MakeStill({{"Chest", 2.0f, 10.0f}}), 0.0f);
	RunFrames(2);

	const i32 upper = animator->AddLayer();
	Play(animator, MakeStill({{"Chest", 10.0f, 90.0f}}), FADE_TIME, upper);
	RunFrames(1);
	EXPECT_TRUE(SamePose(Shown(animator, CHEST_BONE), At(2.0f, 10.0f)));
	RunFrames(25);
	EXPECT_TRUE(SamePose(Shown(animator, CHEST_BONE), At(10.0f, 90.0f)));

	animator->PlayBlend(nullptr, 0, FADE_TIME, upper);
	RunFrames(1);
	EXPECT_TRUE(SamePose(Shown(animator, CHEST_BONE), At(10.0f, 90.0f)));
	RunFrames(25);
	EXPECT_TRUE(SamePose(Shown(animator, CHEST_BONE), At(2.0f, 10.0f)));
}

TEST_F(AnimationFadeFixture, FadeStartsFromShownLayerWeight) {
	Handle<Animator> animator = MakeCharacter();
	Play(animator, MakeStill({{"Chest", 2.0f}}), 0.0f);
	const i32 upper = animator->AddLayer();
	Play(animator, MakeStill({{"Chest", 10.0f}}), 0.0f, upper);
	animator->GetLayer(upper)->weight = 0.0f;
	RunFrames(2);
	ASSERT_TRUE(SamePose(Shown(animator, CHEST_BONE), At(2.0f)));

	animator->GetLayer(upper)->weight = 1.0f;
	Play(animator, MakeStill({{"Chest", 20.0f}}), FADE_TIME, upper);
	RunFrames(1);
	EXPECT_TRUE(SamePose(Shown(animator, CHEST_BONE), At(2.0f)));
	RunFrames(25);
	EXPECT_TRUE(SamePose(Shown(animator, CHEST_BONE), At(20.0f)));
}

TEST_F(AnimationFadeFixture, SnapEndsFadeOnMovedBones) {
	AnimationClip* first = MakeStill({{"Chest", 10.0f, 90.0f}, {"Arm", 10.0f}});
	AnimationClip* second = MakeStill({{"Chest", 0.0f}});
	AnimationClip* third = MakeStill({{"Chest", 4.0f, 30.0f}});

	Handle<Animator> whole = MakeCharacter();
	Handle<Animator> cut = MakeCharacter();
	for (Handle<Animator> who : {whole, cut}) {
		Play(who, first, 0.0f);
	}
	RunFrames(2);
	for (Handle<Animator> who : {whole, cut}) {
		Play(who, second, FADE_TIME);
	}
	RunFrames(5);

	Play(cut, third, 0.0f);
	RunFrames(1);
	EXPECT_TRUE(SamePose(Shown(cut, CHEST_BONE), At(4.0f, 30.0f)));
	ASSERT_GT(Shown(whole, ARM_BONE).position.x, ARM_REST + 1.0f);
	EXPECT_TRUE(SamePose(Shown(cut, ARM_BONE), Shown(whole, ARM_BONE)));
}

TEST_F(AnimationFadeFixture, UpperSnapKeepsBaseFade) {
	struct Case {
		AnimationBlendMode blend;
		f32 weight;
	};
	for (const Case& layer : {Case{AnimationBlendMode::Override, 0.5f}, Case{AnimationBlendMode::Additive, 1.0f}}) {
		AnimationClip* first = MakeStill({{"Chest", 10.0f}});
		AnimationClip* second = MakeStill({{"Chest", 0.0f}});
		Handle<Animator> whole = MakeCharacter();
		Handle<Animator> snapped = MakeCharacter();
		for (Handle<Animator> who : {whole, snapped}) {
			Play(who, first, 0.0f);
		}
		RunFrames(2);
		for (Handle<Animator> who : {whole, snapped}) {
			Play(who, second, FADE_TIME);
		}
		RunFrames(5);

		const i32 upper = snapped->AddLayer();
		snapped->GetLayer(upper)->blend = layer.blend;
		snapped->GetLayer(upper)->weight = layer.weight;
		Play(snapped, MakeRamp("Chest", 10.0f), 0.0f, upper);
		RunFrames(1);
		const f32 base = Shown(whole, CHEST_BONE).position.x;
		const f32 added = 10.0f * FRAME_STEP;
		ASSERT_GT(base, 1.0f);
		const f32 expected = layer.blend == AnimationBlendMode::Additive ? base + added : Math::Lerp(base, added, layer.weight);
		EXPECT_NEAR(Shown(snapped, CHEST_BONE).position.x, expected, 2e-3f) << layer.weight;
	}
}

TEST_F(AnimationFadeFixture, BaseSnapKeepsCoveringLayerFade) {
	AnimationClip* low = MakeStill({{"Chest", 2.0f}});
	AnimationClip* lower = MakeStill({{"Chest", 5.0f}});
	AnimationClip* aim = MakeStill({{"Chest", 10.0f}});
	AnimationClip* reload = MakeStill({{"Chest", 20.0f}});

	Handle<Animator> whole = MakeCharacter();
	Handle<Animator> snapped = MakeCharacter();
	i32 upper = -1;
	for (Handle<Animator> who : {whole, snapped}) {
		Play(who, low, 0.0f);
		upper = who->AddLayer();
		Play(who, aim, 0.0f, upper);
	}
	RunFrames(2);
	for (Handle<Animator> who : {whole, snapped}) {
		Play(who, reload, FADE_TIME, upper);
	}
	RunFrames(5);

	Play(snapped, lower, 0.0f);
	RunFrames(1);
	ASSERT_LT(Shown(whole, CHEST_BONE).position.x, 19.0f);
	EXPECT_TRUE(SamePose(Shown(snapped, CHEST_BONE), Shown(whole, CHEST_BONE)));
}

TEST_F(AnimationFadeFixture, LastPlayInFrameSetsFade) {
	AnimationClip* first = MakeStill({{"Chest", 10.0f, 90.0f}});
	AnimationClip* second = MakeStill({{"Chest", 0.0f}});
	AnimationClip* third = MakeStill({{"Chest", 4.0f, 30.0f}});

	Handle<Animator> animator = MakeCharacter();
	Play(animator, MakeStill({{"Chest", 2.0f}}), 0.0f);
	const i32 upper = animator->AddLayer();
	Play(animator, first, 0.0f, upper);
	RunFrames(2);

	Play(animator, second, FADE_TIME, upper);
	Play(animator, third, 0.1f, upper);
	RunFrames(1);
	EXPECT_TRUE(SamePose(Shown(animator, CHEST_BONE), At(10.0f, 90.0f)));
	RunFrames(6);
	EXPECT_FALSE(animator->IsTransitioning());
	EXPECT_TRUE(SamePose(Shown(animator, CHEST_BONE), At(4.0f, 30.0f)));

	Play(animator, second, FADE_TIME, upper);
	Play(animator, first, 0.0f, upper);
	RunFrames(1);
	EXPECT_FALSE(animator->IsTransitioning());
	EXPECT_TRUE(SamePose(Shown(animator, CHEST_BONE), At(10.0f, 90.0f)));
}

TEST_F(AnimationFadeFixture, LongestLayerFadeUsed) {
	Handle<Animator> animator = MakeCharacter();
	Play(animator, MakeStill({{"Chest", 10.0f}}), 0.0f);
	const i32 upper = animator->AddLayer();
	Play(animator, MakeStill({{"Arm", 10.0f}}), 0.0f, upper);
	RunFrames(2);

	Play(animator, MakeStill({{"Arm", 5.0f}}), 0.1f, upper);
	Play(animator, MakeStill({{"Chest", 0.0f}}), FADE_TIME);
	RunFrames(11);
	EXPECT_TRUE(animator->IsTransitioning());
	EXPECT_GT(Shown(animator, CHEST_BONE).position.x, 1.0f);
	EXPECT_GT(Shown(animator, ARM_BONE).position.x, 5.5f);
}

TEST_F(AnimationFadeFixture, FirstPlaySnapsToClip) {
	Handle<Animator> animator = MakeCharacter();
	Play(animator, MakeStill({{"Chest", 10.0f, 90.0f}}), FADE_TIME);
	RunFrames(1);
	EXPECT_FALSE(animator->IsTransitioning());
	EXPECT_TRUE(SamePose(Shown(animator, CHEST_BONE), At(10.0f, 90.0f)));

	animator->SetEnabled(false);
	animator->SetEnabled(true);
	Play(animator, MakeStill({{"Chest", 4.0f, 30.0f}}), FADE_TIME);
	RunFrames(1);
	EXPECT_FALSE(animator->IsTransitioning());
	EXPECT_TRUE(SamePose(Shown(animator, CHEST_BONE), At(4.0f, 30.0f)));
}

TEST_F(AnimationFadeFixture, FadeDecaysByFrameLength) {
	const BoneTransform start = At(10.0f, 90.0f);
	Handle<Animator> animator = MakeCharacter();
	Play(animator, MakeStill({{"Chest", 10.0f, 90.0f}}), 0.0f);
	RunFrames(2);
	Play(animator, MakeStill({{"Chest", 0.0f}}), FADE_TIME);
	RunFrames(1);

	RunUpdate(0.2f);
	EXPECT_TRUE(SamePose(Shown(animator, CHEST_BONE), Carried(At(0.0f), start, start, 0.2f)));
	RunUpdate(0.2f);
	EXPECT_FALSE(animator->IsTransitioning());
	EXPECT_TRUE(SamePose(Shown(animator, CHEST_BONE), At(0.0f)));
}

TEST_F(AnimationFadeFixture, FadeStartsFromScriptedBone) {
	Handle<Animator> animator = MakeCharacter();
	Play(animator, MakeStill({{"Chest", 1.0f}}), 0.0f);
	RunFrames(2);
	animator->GetSkeleton()->SetBoneLocalPose(ARM_BONE, At(7.0f, 60.0f));

	Play(animator, MakeStill({{"Chest", 1.0f}, {"Arm", 10.0f, 90.0f}}), FADE_TIME);
	RunFrames(1);
	EXPECT_TRUE(SamePose(Shown(animator, ARM_BONE), At(7.0f, 60.0f)));
	RunFrames(25);
	EXPECT_TRUE(SamePose(Shown(animator, ARM_BONE), At(10.0f, 90.0f)));
}

TEST_F(AnimationFadeFixture, RootMotionFadesInPlace) {
	AnimationClip* run = MakeRamp("Hips", 4.0f);
	run->bakeRootMotionIntoPose = false;
	AnimationClip* idle = MakeStill({{"Hips", 0.0f, 30.0f}});

	Handle<Animator> animator = MakeCharacter();
	animator->SetApplyRootMotion(true);
	Handle<SceneObject> object = animator->GetOwner();
	Play(animator, run, 0.0f);
	RunFrames(20);
	ASSERT_NEAR(object->GetLocalPosition().x, 1.6f, 1e-3f);

	Play(animator, idle, FADE_TIME);
	RunFrames(1);
	ASSERT_FALSE(animator->IsExtractingRootMotion());
	EXPECT_TRUE(SamePose(Shown(animator, HIPS_BONE), At(0.0f)));
	RunFrames(25);
	EXPECT_NEAR(object->GetLocalPosition().x, 1.6f, 1e-3f);
	EXPECT_TRUE(SamePose(Shown(animator, HIPS_BONE), At(0.0f, 30.0f)));

	Play(animator, run, FADE_TIME);
	RunFrames(1);
	ASSERT_TRUE(animator->IsExtractingRootMotion());
	EXPECT_TRUE(SamePose(Shown(animator, HIPS_BONE), At(0.0f, 30.0f)));
	RunFrames(24);
	EXPECT_TRUE(SamePose(Shown(animator, HIPS_BONE), At(0.0f)));
	EXPECT_NEAR(object->GetLocalPosition().x, 3.6f, 2e-3f);
}

TEST_F(AnimationFadeFixture, CutFadeContinuesAnchoredRoot) {
	AnimationClip* run = MakeRamp("Hips", 4.0f);
	AnimationClip* sprint = MakeRamp("Hips", 8.0f, AnimationLoopMode::Loop, 1.0f);
	run->bakeRootMotionIntoPose = false;
	sprint->bakeRootMotionIntoPose = false;

	Handle<Animator> animator = MakeCharacter();
	Play(animator, MakeStill({{"Hips", 2.0f, 30.0f}}), 0.0f);
	RunFrames(2);
	Play(animator, run, FADE_TIME);
	RunFrames(6);
	const BoneTransform start = At(2.0f, 30.0f);
	const BoneTransform before = Carried(At(0.0f), start, start, 5.0f * FRAME_STEP);
	const BoneTransform shown = Carried(At(0.0f), start, start, 6.0f * FRAME_STEP);
	ASSERT_TRUE(SamePose(Shown(animator, HIPS_BONE), before));

	Play(animator, sprint, FADE_TIME);
	RunFrames(1);
	EXPECT_TRUE(SamePose(Shown(animator, HIPS_BONE), shown));
	RunFrames(1);
	EXPECT_TRUE(SamePose(Shown(animator, HIPS_BONE), Carried(At(0.0f), before, shown, FRAME_STEP)));
	RunFrames(20);
	EXPECT_TRUE(SamePose(Shown(animator, HIPS_BONE), At(0.0f)));
}

#endif
