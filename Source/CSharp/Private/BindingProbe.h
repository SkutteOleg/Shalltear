#pragma once

#include "Shalltear/Core/Math/Color.h"
#include "Shalltear/Core/Math/Quat.h"
#include "Shalltear/Core/Math/Vector.h"
#include "Shalltear/Core/Scene/SceneObject.h"
#include "Shalltear/Core/Scene/SceneSystem.h"
#include "Shalltear/Core/Types.h"
#include "Shalltear/Core/UI/UIPanelRenderer.h"

#include <span>
#include <string_view>
#include <vector>

namespace Shalltear::CSharpImpl::BindingProbe {

	i32 GetMathCaseCount() noexcept;
	i32 EvaluateMath(std::string_view name, std::span<const f32> inputs, std::span<f32> outputs);

	bool EchoBool(bool value) noexcept;
	i32 EchoI32(i32 value) noexcept;
	u32 EchoU32(u32 value) noexcept;
	i64 EchoI64(i64 value) noexcept;
	u64 EchoU64(u64 value) noexcept;
	f32 EchoF32(f32 value) noexcept;
	f64 EchoF64(f64 value) noexcept;
	Vec2 EchoVec2(const Vec2& value) noexcept;
	Vec3 EchoVec3(const Vec3& value) noexcept;
	Vec4 EchoVec4(const Vec4& value) noexcept;
	Quat EchoQuat(const Quat& value) noexcept;
	Color EchoColor(const Color& value) noexcept;
	f64 Mix(bool flag, i32 count, f32 scale, const Vec3& position, f64 weight, const Vec4& plane, u64 mask, const Quat& rotation,
			const Color& tint, const Vec2& offset) noexcept;

	Vec3 SumGuarded(const Vec3& first, const Vec4& second);
	bool IsPositive(f32 value);
	void Throw();
	i32 SumBytes(std::string_view text);

	void Record(std::string_view text);
	std::vector<str> TakeRecords();

	SceneObject* CreateObject(std::string_view name);
	i32 Touch(SceneObject& target);
	i32 GetTouches();
	i32 GetAliveChecks();
	void RunFrames(i32 count);
	void StepFrames(i32 count, f32 unscaledDelta, i32 fixedSteps);

	i32 CallTriple(i32 value);
	str CallJoin(std::string_view left, const Vec3& middle, SceneObject* right);
	void CallThrow();
	bool IsExported(std::string_view name);
	u64 FindAsset(std::string_view path);
	u64 MakeDerivedText();
	void FreeDerivedText(u64 id);
	u64 MakeAsset(std::string_view typeName);
	u64 MakeSkeletonAsset();
	u64 MakeMesh(i32 blendShapes);
	std::string_view ImporterLabel(std::string_view extension);
	std::string_view ImporterFileName(std::string_view extension);
	bool ImporterDependsOnTextureFamily(std::string_view extension);
	bool ImporterDependsOnShaderTarget(std::string_view extension);
	void ClickElement(UIPanelRenderer& panel, u64 element);
	void UpdateUI(UIPanelRenderer& panel);
	bool HasClickHandler(UIPanelRenderer& panel, u64 element);
	void FreeAsset(u64 id);

	using DriverFn = i32 (*)(i32 op, i32 first, i32 second);
	void SetDriver(DriverFn driver);
	using AssetFinderFn = u64 (*)(std::string_view path);
	void SetAssetFinder(AssetFinderFn finder);
	i32 Drive(i32 op, i32 first, i32 second);

} // namespace Shalltear::CSharpImpl::BindingProbe
