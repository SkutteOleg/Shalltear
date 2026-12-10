#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Graphics/ShaderTarget.h"
#include "Shalltear/Core/Graphics/TextureFamily.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/Editor/BuildProfile.h"
#include "Shalltear/Editor/EditorAPI.h"

#include <string_view>

namespace Shalltear {

	class BuildContext;

	struct BuildDevice {
		str serial;
		str label;
		bool ready = false;
	};

	struct BuildSettingAssignment {
		str key;
		str value;
	};

	struct BuildSettingChoice {
		str value;
		str label;
		Vector<BuildSettingAssignment> companionUpdates{GetMemoryResource(MemTag::Editor)};
	};

	class SHALLTEAR_EDITOR_API IBuildDeviceRunner {
	public:
		virtual ~IBuildDeviceRunner() = default;

		// outMessage: failure, or how to connect a device when out is empty
		virtual bool ListDevices(Vector<BuildDevice>& out, str& outMessage) const = 0;

		virtual str GetChosenDevice() const = 0;

		virtual void ChooseDevice(std::string_view serial) const = 0;

		// 1 run at a time, its log in Console
		virtual bool Begin(const str& projectPath, const str& profile, const str& artifact, str& outError) const = 0;

		virtual bool IsRunning() const = 0;

		virtual void Stop() const = 0;

		virtual bool AttachDebugger(str& outError) const = 0;

		virtual int RunToEnd(const str& projectPath, const str& profile, const str& artifact, const str& serial, u32 frames) const = 0;
	};

	class SHALLTEAR_EDITOR_API IBuildTarget {
	public:
		virtual ~IBuildTarget() = default;

		virtual std::string_view GetId() const = 0;

		virtual std::string_view GetDisplayName() const = 0;

		virtual bool IsAvailable(str& outReason) const = 0;

		virtual bool RequiresMonotonicBuildNumber() const { return false; }

		virtual TextureFamily GetTextureFamily() const { return TextureFamily::Desktop; }

		virtual bool UsesTextureFamily(const ResolvedProfile&, TextureFamily family) const { return family == GetTextureFamily(); }

		virtual ShaderTarget GetShaderTarget() const { return ShaderTarget::Spirv; }

		virtual void DescribeSettings(Vector<BuildSettingDesc>& out) const = 0;

		virtual void Validate(const str& projectPath, const ResolvedProfile& profile,
							  Vector<BuildIssue>& out) const = 0;

		virtual void ConfigurePipeline(BuildContext& context) const = 0;

		virtual str GetLaunchCommand(const BuildContext& context) const = 0;

		virtual const IBuildDeviceRunner* GetDeviceRunner() const { return nullptr; }

		virtual bool HasSettingChoices(std::string_view) const { return false; }

		virtual void ListSettingChoices(std::string_view, const str&, const ResolvedProfile&,
										Vector<BuildSettingChoice>&) const {}

		virtual str GetSettingBrowseFolder(std::string_view, const str&, const ResolvedProfile&) const { return {}; }

		virtual void GatherCompanionUpdates(std::string_view, std::string_view, const str&,
											const ResolvedProfile&, Vector<BuildSettingAssignment>&) const {}
	};

	class SHALLTEAR_EDITOR_API BuildTargetRegistry {
	public:
		static void RegisterBuiltIns();
		static void Shutdown();

		static bool Register(const IBuildTarget* target, const void* owner = nullptr);

		static const IBuildTarget* Find(std::string_view id);

		static u32 UnregisterOwnedBy(const void* owner);

		static void GetTargetIds(Vector<str>& out);

		static str GetDefaultTargetId();

		static void GetSchemaFor(std::string_view id, Vector<BuildSettingDesc>& out);
	};

} // namespace Shalltear
