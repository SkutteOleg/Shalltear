#pragma once

#include "Shalltear/Core/Math/Vector.h"
#include "Shalltear/Editor/BuildTarget.h"
#include "Shalltear/Editor/EditorAPI.h"

#include <string_view>

namespace Shalltear {

	class SHALLTEAR_EDITOR_API WebTarget : public IBuildTarget {
	public:
		static constexpr std::string_view Id = "Web";
		static constexpr std::string_view Triple = "wasm32-unknown-emscripten";
		static constexpr i32 MIN_MEMORY_LIMIT = 256;
		static constexpr i32 MAX_MEMORY_LIMIT = 4096;

		std::string_view GetId() const override { return Id; }
		std::string_view GetDisplayName() const override { return "Web"; }

		bool IsAvailable(str& outReason) const override;
		ShaderTarget GetShaderTarget() const override { return ShaderTarget::WGSL; }
		bool UsesTextureFamily(const ResolvedProfile& profile, TextureFamily family) const override;
		void DescribeSettings(Vector<BuildSettingDesc>& out) const override;
		void Validate(const str& projectPath, const ResolvedProfile& profile, Vector<BuildIssue>& out) const override;
		void ConfigurePipeline(BuildContext& context) const override;
		str GetLaunchCommand(const BuildContext& context) const override;
		const IBuildDeviceRunner* GetDeviceRunner() const override;

		static void RegisterSteps();
		static void RegisterIssueActions();

		static Vec2I PlayerResolution();
		static str ReadPageTemplate(const str& projectRoot, const str& setting, str& outName, str* outTemplateDir = nullptr);
	};

} // namespace Shalltear
