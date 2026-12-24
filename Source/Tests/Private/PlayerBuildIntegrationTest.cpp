#include "TestsPCH.h"

#include "DeviceLossHarness.h"
#include "TestPlatform.h"

#include "Shalltear/Core/Asset/AssetDatabase.h"
#include "Shalltear/Core/Config.h"
#include "Shalltear/Core/Graphics/Camera.h"
#include "Shalltear/Core/Graphics/Environment.h"
#include "Shalltear/Core/Graphics/GraphicsProfile.h"
#include "Shalltear/Core/Graphics/MaterialAsset.h"
#include "Shalltear/Core/Graphics/MeshAsset.h"
#include "Shalltear/Core/Graphics/MeshRenderer.h"
#include "Shalltear/Core/Graphics/PrimitiveMesh.h"
#include "Shalltear/Core/Graphics/RHIDevice.h"
#include "Shalltear/Core/Graphics/ShaderAsset.h"
#include "Shalltear/Core/Module.h"
#include "Shalltear/Core/Reflection.h"
#include "Shalltear/Core/Scene.h"
#include "Shalltear/Core/Settings.h"
#include "Shalltear/Core/StringUtil.h"

#include "Shalltear/Editor/BuildPipeline.h"
#include "Shalltear/Editor/BuildProfile.h"
#include "Shalltear/Editor/BuildTarget.h"
#include "Shalltear/Editor/ChildProcess.h"
#include "Shalltear/Editor/CompileService.h"
#include "Shalltear/Editor/CookOps.h"
#include "Shalltear/Editor/CppToolchain.h"
#include "Shalltear/Editor/ScriptProjectOps.h"

#include "Asset/PakReader.h"
#include "StaticLinkAnchors.h"

#include "ScopedSettingsStore.h"
#include "StaleSDK.h"
#include "Android/AndroidCrashes.h"
#include "Android/AndroidKeystore.h"
#include "Android/AndroidSigning.h"
#include "Android/AndroidSteps.h"
#include "Targets/AndroidTarget.h"
#include "Targets/WebTarget.h"
#include "Web/WebPage.h"
#include "Web/WebSymbols.h"
#include "Web/WebToolchain.h"
#include "ZipWriter.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <format>
#include <filesystem>
#include <fstream>
#include <cwchar>
#include <iterator>
#include <sstream>
#include <thread>

using namespace Shalltear;

namespace {

	constexpr f64 COMPILE_TIMEOUT_SECONDS = 300.0;
	constexpr f64 BUILD_TIMEOUT_SECONDS = 600.0;
	constexpr const char* ANDROID_UPLOAD_PASSWORD = "pw-upload-5Rz";

	std::filesystem::path StagedPlayerExe(const std::filesystem::path& staging, std::string_view name) {
		if (std::string_view(SLT_TEST_HOST_TARGET) == "MacOS") {
			return staging / (str(name) + ".app") / "Contents" / "MacOS" / name;
		}
		return staging / (str(name) + SLT_TEST_PLAYER_SUFFIX);
	}

	std::filesystem::path StagedContentPak(const std::filesystem::path& staging, std::string_view name) {
		if (std::string_view(SLT_TEST_HOST_TARGET) == "MacOS") {
			return staging / (str(name) + ".app") / "Contents" / "Resources" / "Data" / "Content.slpak";
		}
		return staging / "Data" / "Content.slpak";
	}

	std::filesystem::path StagedNotices(const std::filesystem::path& staging, std::string_view name) {
		if (std::string_view(SLT_TEST_HOST_TARGET) == "MacOS") {
			return staging / (str(name) + ".app") / "Contents" / "Resources" / "THIRD-PARTY-NOTICES.txt";
		}
		return staging / "THIRD-PARTY-NOTICES.txt";
	}

	constexpr const char* PLAYER_MARKER = "SHALLTEAR_PLAYER_PROBE";

	constexpr const char* HUD_MARKER = "SHALLTEAR_HUD_PROBE";

	constexpr const char* DATA_MARKER = "SHALLTEAR_DATA_PROBE";

	constexpr const char* EXTENSION_MARKER = "SHALLTEAR_EXTENSION_PROBE";

	constexpr const char* EXTENSION_SOURCE = R"(#include "Shalltear.h"
#include "Shalltear/Core/Frame/FrameStages.h"
#include "Shalltear/Core/Module/ModuleEvents.h"

#include "Game/BuildStamp.h"

using namespace Shalltear;

namespace {

	u32 _endFrameRuns = 0;

	class ReadyProbe final : public Object {
	public:
		void OnReady(const EmptyEventPayload&) {
			SLT_LOG_INFO("PlayerProbe", "SHALLTEAR_EXTENSION_PROBE ready");
		}
	};

	void OnEndFrame(const FrameStageArgs&, void*) {
		if (++_endFrameRuns == 1) {
			SLT_LOG_INFO("PlayerProbe", "SHALLTEAR_EXTENSION_PROBE stage");
		}
	}

	void RegisterExtensions(const void* owner) {
		const TypeInfo* component = TypeRegistry::FindType(StringHash("ExampleComponent"));
		SLT_LOG_INFO("PlayerProbe", "SHALLTEAR_EXTENSION_PROBE registered owned={}",
					 component && component->ownerModule == owner ? "yes" : "no");
		FrameStages::Register(FrameStage::EndFrame, FrameStagePosition::Normal, &OnEndFrame, nullptr, owner);
		if (BuildStamp::IsPlayer) {
			ModuleEvents::ExtensionsRegistered.Subscribe(EventBus::GetGlobal(), Handle<ReadyProbe>(New<ReadyProbe>(MemTag::Scene)), &ReadyProbe::OnReady);
		}
	}

}

SLT_IMPLEMENT_CORE_EXTENSIONS(&RegisterExtensions)
)";

	constexpr int HUD_SHEET_WIDTH = 240;
	constexpr int HUD_INLINE_HEIGHT = 64;

	constexpr const char* HUD_SHEET = R"(.hud {
	width: 240px;
	padding: 8px;
	flex-direction: column;
}

.hud-line {
	height: 20px;
}
)";

	constexpr const char* HUD_SLOT_DOCUMENT = R"(<ui version="1">
	<panel class="hud-line">
		<panel id="slot-label">slot</panel>
	</panel>
</ui>
)";

	constexpr const char* HUD_DOCUMENT = R"(<ui version="1">
	<sheet src="project://Assets/UI/Hud.slss"/>
	<template src="project://Assets/UI/HudSlot.slxml" name="Slot"/>
	<panel id="hud-panel" class="hud" style="height: 64px">
		<panel class="hud-line" id="hud-title">Shalltear</panel>
		<instance template="Slot" id="hud-score">
			<attribute-overrides element-id="slot-label">Score 0</attribute-overrides>
		</instance>
		<button id="hud-pause" text="Pause"/>
	</panel>
</ui>
)";

	constexpr const char* HUD_COMPONENT_HEADER = R"(#pragma once

#include "Shalltear/Core/Handle.h"
#include "Shalltear/Core/Reflection.h"
#include "Shalltear/Core/Scene/Behavior.h"
#include "Shalltear/Core/UI/UIDocument.h"
#include "Shalltear/Core/UI/UITypes.h"

namespace Shalltear::UI {
	class Context;
}

class HudComponent : public Shalltear::Behavior {
public:
	SLT_REFLECT_COMPONENT(HudComponent, Shalltear::Behavior)
	SLT_REFLECT_FIELD(document)
	SLT_END_REFLECT()

	Shalltear::Handle<Shalltear::UIDocumentAsset> document;

protected:
	void OnEnable() override;
	void OnUpdate() override;

private:
	Shalltear::UI::Context* _context = nullptr;
	Shalltear::UI::ElementHandle _panel;
	Shalltear::UI::ElementHandle _pause;
	Shalltear::u32 _framesSeen = 0;
	bool _reported = false;
};
)";

	constexpr const char* HUD_COMPONENT_SOURCE = R"(#include "HudComponent.h"

#include "Shalltear/Core/Asset/AssetDatabase.h"
#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/StringHash.h"
#include "Shalltear/Core/UI/Context.h"
#include "Shalltear/Core/UI/UIDocument.h"
#include "Shalltear/Core/UI/UISystem.h"
#include "Shalltear/Core/Window/WindowSystem.h"

using namespace Shalltear;

SLT_REGISTER_TYPE(HudComponent)

namespace {

	u32 CountSubtree(UI::Context& context, UI::ElementHandle handle) {
		const UI::Element* element = context.GetElement(handle);
		if (!element) {
			return 0;
		}
		u32 count = 1;
		for (u32 child = element->firstChild; child != UI::INVALID_UI_INDEX;) {
			UI::ElementHandle childHandle = context.MakeHandle(child);
			count += CountSubtree(context, childHandle);
			const UI::Element* resolved = context.GetElement(childHandle);
			child = resolved ? resolved->nextSibling : UI::INVALID_UI_INDEX;
		}
		return count;
	}

}

void HudComponent::OnEnable() {
	Handle<Window> window = WindowSystem::GetPrimaryWindow();
	if (!window.IsValid()) {
		SLT_LOG_INFO("PlayerProbe", "SHALLTEAR_HUD_PROBE no-window");
		return;
	}
	UI::Context* context = UISystem::CreateContext(window);
	if (!context) {
		SLT_LOG_INFO("PlayerProbe", "SHALLTEAR_HUD_PROBE no-context");
		return;
	}

	UIDocumentAsset* document = this->document.Get();
	if (!document) {
		SLT_LOG_ERROR("PlayerProbe", "SHALLTEAR_HUD_PROBE no-document");
		return;
	}

	UIInstantiateDesc desc;
	desc.font = UISystem::GetDefaultFont();
	Vector<UIInstantiateMapping> mapping{GetMemoryResource(MemTag::UI)};
	document->Instantiate(*context, context->GetRoot(), desc, mapping);

	str title;
	str score;
	for (const UIInstantiateMapping& entry : mapping) {
		if (!entry.node) {
			continue;
		}
		if (entry.node->id == "hud-panel") {
			_panel = entry.element;
		} else if (entry.node->id == "hud-title") {
			title = context->GetTextString(entry.element);
		} else if (entry.node->id == "slot-label") {
			score = context->GetTextString(entry.element);
		} else if (entry.node->id == "hud-pause") {
			_pause = entry.element;
		}
	}
	_context = context;
	SLT_LOG_INFO("PlayerProbe", "SHALLTEAR_HUD_PROBE built nodes={} title='{}' score='{}'",
				 mapping.size(), title, score);
}

void HudComponent::OnUpdate() {
	if (_reported || !_context || ++_framesSeen < 3) {
		return;
	}
	_reported = true;
	if (!UISystem::IsContextLive(_context)) {
		SLT_LOG_ERROR("PlayerProbe", "SHALLTEAR_HUD_PROBE context-died");
		return;
	}
	if (!_context->IsAlive(_panel)) {
		SLT_LOG_ERROR("PlayerProbe", "SHALLTEAR_HUD_PROBE no-panel");
		return;
	}

	const UI::LayoutData& layout = _context->GetLayout(_panel);
	u32 pauseSubtree = CountSubtree(*_context, _pause);
	u32 pauseKids = pauseSubtree > 0 ? pauseSubtree - 1 : 0;
	f32 scale = _context->GetContentScale();
	if (scale <= 0.0f) {
		scale = 1.0f;
	}
	SLT_LOG_INFO("PlayerProbe", "SHALLTEAR_HUD_PROBE laid-out width={} height={} scale={} elements={} pause-kids={} quads={}",
				 static_cast<i32>(layout.borderBox.w / scale), static_cast<i32>(layout.borderBox.h / scale),
				 scale, CountSubtree(*_context, _panel), pauseKids, UISystem::GetStats().quads);
}
)";

	constexpr const char* POTION_CONFIG_HEADER = R"(#pragma once

#include "Shalltear/Core/Asset/DataAsset.h"

class PotionConfig : public Shalltear::DataAsset {
public:
	SLT_REFLECT_CLASS(PotionConfig)
	SLT_REFLECT_PARENT(Shalltear::DataAsset)
	SLT_CREATE_ASSET_MENU("Potion", ".potion")
	SLT_REFLECT_FIELD(healAmount)
	SLT_REFLECT_FIELD(displayName)
	SLT_END_REFLECT()

	Shalltear::i32 healAmount = 10;
	Shalltear::str displayName = "Potion";
};
)";

	constexpr const char* POTION_CONFIG_SOURCE = R"(#include "PotionConfig.h"

SLT_REGISTER_TYPE(PotionConfig)
)";

	constexpr const char* POTION_DRINKER_HEADER = R"(#pragma once

#include "PotionConfig.h"

#include "Shalltear/Core/Handle.h"
#include "Shalltear/Core/Reflection.h"
#include "Shalltear/Core/Scene/Behavior.h"

class PotionDrinker : public Shalltear::Behavior {
public:
	SLT_REFLECT_COMPONENT(PotionDrinker, Shalltear::Behavior)
	SLT_REFLECT_FIELD(potion)
	SLT_END_REFLECT()

	Shalltear::Handle<PotionConfig> potion;

protected:
	void OnEnable() override;
};
)";

	constexpr const char* POTION_DRINKER_SOURCE = R"(#include "PotionDrinker.h"

#include "Shalltear/Core/Log.h"

using namespace Shalltear;

SLT_REGISTER_TYPE(PotionDrinker)

void PotionDrinker::OnEnable() {
	PotionConfig* resolved = potion.Get();
	if (!resolved) {
		SLT_LOG_INFO("PlayerProbe", "SHALLTEAR_DATA_PROBE no-potion");
		return;
	}
	SLT_LOG_INFO("PlayerProbe", "SHALLTEAR_DATA_PROBE heal={} name='{}'", resolved->healAmount, resolved->displayName);
}
)";

	std::filesystem::path RepoDir(const char* relative) {
		std::error_code ec;
		std::filesystem::path probe = std::filesystem::current_path(ec);
		for (int depth = 0; depth < 6 && !probe.empty(); ++depth) {
			std::filesystem::path candidate = probe / relative;
			if (std::filesystem::exists(candidate, ec)) {
				return candidate;
			}
			std::filesystem::path parent = probe.parent_path();
			if (parent == probe) {
				break;
			}
			probe = parent;
		}
		return {};
	}

	str RunCommand(const str& commandLine, int& outExitCode) {
		return TestPlatform::RunCommand(commandLine, outExitCode);
	}

	str ReadAllBytes(const std::filesystem::path& path) {
		std::ifstream file(path, std::ios::binary);
		return str((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
	}

	void WriteSolidTGA(const std::filesystem::path& path, u32 edge, const u8 (&rgba)[4]) {
		str bytes(18, '\0');
		bytes[2] = 2;
		bytes[12] = static_cast<char>(edge & 0xFF);
		bytes[13] = static_cast<char>(edge >> 8);
		bytes[14] = static_cast<char>(edge & 0xFF);
		bytes[15] = static_cast<char>(edge >> 8);
		bytes[16] = 32;
		bytes[17] = 0x28;
		for (u32 i = 0; i < edge * edge; ++i) {
			bytes += static_cast<char>(rgba[2]);
			bytes += static_cast<char>(rgba[1]);
			bytes += static_cast<char>(rgba[0]);
			bytes += static_cast<char>(rgba[3]);
		}
		std::ofstream file(path, std::ios::binary | std::ios::trunc);
		file << bytes;
	}

	class PlayerBuildIntegrationTest : public ::testing::Test {
	protected:
		std::filesystem::path _root;
		str _config;
		std::unique_ptr<ScopedUserDataDirectory> _userData;

		void SetUp() override {
			_sdkRoot = ScriptProjectOps::GetSDKRoot();
			if (_sdkRoot.empty()) {
				GTEST_SKIP() << "no Shalltear CMake package found";
			}
			str linkMode = ReadPackageLinkMode(_sdkRoot);
			if (linkMode != "STATIC") {
				GTEST_SKIP() << "this SDK is " << (linkMode.empty() ? "unknown" : linkMode) << ". Player links the game statically";
			}

			CppToolchain::DiscoveryOptions options;
			options.sdkRoot = _sdkRoot;
			CppToolchain::ToolchainInfo toolchain = CppToolchain::Discover(options);
			if (!toolchain.IsComplete()) {
				GTEST_SKIP() << "toolchain incomplete:\n"
							 << CppToolchain::Describe(toolchain);
			}
			_cmakePath = toolchain.cmake.path;

			static std::atomic<u64> counter{0};
			u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
			_root = std::filesystem::temp_directory_path() /
					("shalltear_player_" + std::to_string(stamp) + "_" + std::to_string(counter.fetch_add(1)));
			std::filesystem::create_directories(_root);

			_userData = std::make_unique<ScopedUserDataDirectory>(_root / "UserData");

			FileSystem::Mount("project", Path(_root.generic_string()));

			_engineAssets = RepoDir("EngineAssets");
			ASSERT_FALSE(_engineAssets.empty());
			FileSystem::Mount("engine", Path(_engineAssets.generic_string()));

			_config = str(ScriptProjectOps::GetActiveConfigName());
			AssetDatabase::Initialize();
			SceneSystem::Initialize();
			ModuleSystem::Initialize();
		}

		void TearDown() override {
			if (_root.empty()) {
				return;
			}
			Settings::Terminate();
			SceneSystem::Terminate();
			ModuleSystem::Terminate();
			AssetDatabase::Terminate();
			BuildStepRegistry::Shutdown();
			BuildTargetRegistry::Shutdown();
			FileSystem::Unmount("engine");
			FileSystem::Unmount("project");
			_userData.reset();
			std::error_code ec;
			std::filesystem::remove_all(_root, ec);
		}

		str Root() const { return _root.generic_string(); }
		const str& SDKRoot() const { return _sdkRoot; }
		const std::filesystem::path& EngineAssets() const { return _engineAssets; }

		void WriteFile(const str& relative, const str& contents) {
			std::filesystem::path target = _root / relative;
			std::error_code ec;
			std::filesystem::create_directories(target.parent_path(), ec);
			std::ofstream file(target, std::ios::binary | std::ios::trunc);
			file << contents;
		}

		str RunCMake(const str& arguments, int& outExitCode) const {
			return RunCommand("\"" + _cmakePath + "\" " + arguments, outExitCode);
		}

		bool RunCompile(CompileService& service) const {
			CompileRequest request;
			request.projectPath = Root();
			if (!service.RequestCompile(request)) {
				return false;
			}
			auto deadline = std::chrono::steady_clock::now() +
							std::chrono::duration<f64>(COMPILE_TIMEOUT_SECONDS);
			while (service.IsBusy() && std::chrono::steady_clock::now() < deadline) {
				service.PumpMainThread();
				std::this_thread::sleep_for(std::chrono::milliseconds(20));
			}
			service.PumpMainThread();
			return service.GetState() == CompileState::Succeeded;
		}

		void WriteProfile(const str& name, const str& target, const Vector<str>& scenes,
						  std::initializer_list<std::pair<const char*, const char*>> settings = {}) const {
			BuildProfile profile;
			profile.name = name;
			profile.target = target;
			profile.SetList("scenes", scenes);
			profile.SetString("configuration", _config);
			for (const auto& [key, value] : settings) {
				profile.SetString(key, value);
			}
			ASSERT_TRUE(BuildProfileOps::SaveProfile(BuildProfileOps::GetProfilePath(Root(), name), profile));
		}

		BuildResult Build(const Vector<str>& profiles, const str& projectPath = {}) const {
			BuildPipeline pipeline;
			BuildRequest request;
			request.projectPath = projectPath.empty() ? Root() : projectPath;
			request.profiles = profiles;
			str refusal;
			EXPECT_TRUE(pipeline.Request(request, refusal)) << refusal;

			auto deadline = std::chrono::steady_clock::now() + std::chrono::duration<f64>(BUILD_TIMEOUT_SECONDS);
			while (pipeline.IsBusy() && std::chrono::steady_clock::now() < deadline) {
				pipeline.PumpMainThread();
				std::this_thread::sleep_for(std::chrono::milliseconds(10));
			}
			EXPECT_FALSE(pipeline.IsBusy()) << BUILD_TIMEOUT_SECONDS << "s";
			return pipeline.GetResult();
		}

		static str DescribeFailure(const BuildResult& result) {
			str out;
			for (const BuildProfileResult& entry : result.profiles) {
				out += entry.profile + ": " + entry.reason + "\n";
				for (const BuildIssue& issue : entry.issues) {
					out += "  " + issue.key + ": " + issue.message + "\n";
				}
			}
			return out;
		}

		str EditorExecutable() const {
			const str dir = Path(ScriptProjectOps::GetEditorExecutablePath()).GetDirectory();
			if (std::string_view(SLT_TEST_HOST_TARGET) == "MacOS") {
				const str bundle = dir + "/Shalltear.app/Contents/MacOS/Shalltear";
				std::error_code ec;
				if (std::filesystem::is_regular_file(std::filesystem::path(bundle), ec)) {
					return bundle;
				}
			}
			return dir + "/Shalltear" SLT_TEST_EXE_SUFFIX;
		}

		struct AndroidPlayerBuild {
			bool attempted = false;
			str skip;
			str log;
			int exitCode = -1;
			std::filesystem::path project;
			std::filesystem::path package;

			~AndroidPlayerBuild() {
				std::error_code ec;
				if (!project.empty()) {
					std::filesystem::remove_all(project.parent_path(), ec);
				}
			}
		};

		const AndroidPlayerBuild& BuildAndroidPlayer() const {
			static AndroidPlayerBuild build;
			if (build.attempted) {
				return build;
			}
			build.attempted = true;
			const std::string_view host = SLT_TEST_HOST_TARGET;
			if (host != "Windows" && host != "Linux" && host != "MacOS") {
				build.skip = "Android builds need a Windows, Linux, or macOS host";
				return build;
			}
			if (!AndroidTools::Locate().missing.empty()) {
				build.skip = "Android tools are missing";
				return build;
			}
			BuildProfileOps::StaticSDKProbe probe;
			BuildProfileOps::FindStaticSDKRoot(probe, AndroidTarget::TripleFor("x86_64"));
			if (probe.root.empty()) {
				build.skip = "no static SDK built for Android (x86_64)";
				return build;
			}
			const u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
			build.project = std::filesystem::temp_directory_path() / ("shalltear_android_player_" + std::to_string(stamp)) / "PocketProbe";
			std::filesystem::create_directories(build.project / "Assets");
			Config projectFile;
			projectFile.SetString("Project", "name", "PocketProbe");
			EXPECT_TRUE(projectFile.Save(Path(build.project.generic_string() + "/Project.ini")));
			BuildProfile profile;
			profile.name = "Phone";
			profile.target = str(AndroidTarget::Id);
			profile.SetList("scenes", Vector<str>{});
			profile.SetString("configuration", _config);
			profile.SetString("architecture", "x86_64");
			profile.SetString("packageName", "com.shalltear.pocketprobe");
			profile.SetString("buildNumber", "4");
			EXPECT_TRUE(BuildProfileOps::SaveProfile(BuildProfileOps::GetProfilePath(build.project.generic_string(), "Phone"), profile));
			build.log = RunCommand("\"" + EditorExecutable() + "\" --project \"" + build.project.generic_string() + "\" --build Phone", build.exitCode);
			build.package = build.project / "Builds" / "Phone" / "PocketProbe.apk";
			return build;
		}

		const AndroidPlayerBuild& BuildAndroidBundle() const {
			static AndroidPlayerBuild build;
			if (build.attempted) {
				return build;
			}
			build.attempted = true;
			const AndroidPlayerBuild& apk = BuildAndroidPlayer();
			if (!apk.skip.empty()) {
				build.skip = apk.skip;
				return build;
			}
			const AndroidTools tools = AndroidTools::Locate();
			const u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
			build.project = std::filesystem::temp_directory_path() / ("shalltear_android_bundle_" + std::to_string(stamp)) / "PocketBundle";
			std::filesystem::create_directories(build.project / "Assets");
			Config projectFile;
			projectFile.SetString("Project", "name", "PocketBundle");
			EXPECT_TRUE(projectFile.Save(Path(build.project.generic_string() + "/Project.ini")));

			AndroidKeystore::CreateDesc key;
			key.keystore = (build.project / "upload.p12").generic_string();
			key.alias = "upload";
			key.password = ANDROID_UPLOAD_PASSWORD;
			key.ownerName = "Pocket Bundle";
			const AndroidSigning::Command create = AndroidKeystore::MakeCreateCommand(tools, key);
			ChildProcess child;
			EXPECT_TRUE(child.Start(create.commandLine, build.project.generic_string(), create.variables));
			i32 created = -1;
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(120);
			while (!child.TryFinish(created) && std::chrono::steady_clock::now() < deadline) {
				std::this_thread::sleep_for(std::chrono::milliseconds(10));
			}
			EXPECT_EQ(created, 0);

			BuildProfile profile;
			profile.name = "Store";
			profile.target = str(AndroidTarget::Id);
			profile.SetList("scenes", Vector<str>{});
			profile.SetString("configuration", "Release");
			profile.SetString("architecture", "x86_64");
			profile.SetString("packageName", "com.shalltear.pocketbundle");
			profile.SetString("packageFormat", "AAB");
			profile.SetString("buildNumber", "7");
			profile.SetString("copyDebugSymbols", "true");
			profile.SetString("keystore", "upload.p12");
			profile.SetString("keyAlias", "upload");
			profile.SetString("keystorePassword", "${ENV:SLT_TEST_UPLOAD_PASSWORD}");
			EXPECT_TRUE(BuildProfileOps::SaveProfile(BuildProfileOps::GetProfilePath(build.project.generic_string(), "Store"), profile));
			const str previous = TestPlatform::GetEnvironment("SLT_TEST_UPLOAD_PASSWORD");
			TestPlatform::SetEnvironment("SLT_TEST_UPLOAD_PASSWORD", ANDROID_UPLOAD_PASSWORD);
			build.log = RunCommand("\"" + EditorExecutable() + "\" --project \"" + build.project.generic_string() + "\" --build Store", build.exitCode);
			TestPlatform::SetEnvironment("SLT_TEST_UPLOAD_PASSWORD", previous);
			build.package = build.project / "Builds" / "Store" / "PocketBundle.aab";
			return build;
		}
		const AndroidPlayerBuild& BuildAndroidGradle() const {
			static AndroidPlayerBuild build;
			if (build.attempted) {
				return build;
			}
			build.attempted = true;
			const AndroidPlayerBuild& apk = BuildAndroidPlayer();
			if (!apk.skip.empty()) {
				build.skip = apk.skip;
				return build;
			}
			int reached = -1;
			RunCommand("curl -sSI --max-time 30 https://dl.google.com/dl/android/maven2/com/android/tools/build/gradle/maven-metadata.xml", reached);
			if (reached != 0) {
				build.skip = "no network: a Gradle build downloads the Android Gradle plugin";
				return build;
			}
			const u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
			build.project = std::filesystem::temp_directory_path() / ("shalltear_android_gradle_" + std::to_string(stamp)) / "PocketGradle";
			std::filesystem::create_directories(build.project / "Assets");
			std::filesystem::create_directories(build.project / "Android" / "src" / "com" / "shalltear" / "pocketgradle");
			Config projectFile;
			projectFile.SetString("Project", "name", "PocketGradle");
			EXPECT_TRUE(projectFile.Save(Path(build.project.generic_string() + "/Project.ini")));
			EXPECT_TRUE(FileSystem::WriteTextFile(Path((build.project / "Android" / "src" / "com" / "shalltear" / "pocketgradle" / "Probe.java").generic_string()),
												  "package com.shalltear.pocketgradle;\n\npublic final class Probe {\n\tpublic static int answer() {\n\t\treturn 42;\n\t}\n}\n"));
			BuildProfile profile;
			profile.name = "Phone";
			profile.target = str(AndroidTarget::Id);
			profile.SetList("scenes", Vector<str>{});
			profile.SetString("configuration", _config);
			profile.SetString("architecture", "x86_64");
			profile.SetString("packageName", "com.shalltear.pocketgradle");
			profile.SetString("buildNumber", "5");
			profile.SetString("buildSystem", "Gradle");
			EXPECT_TRUE(BuildProfileOps::SaveProfile(BuildProfileOps::GetProfilePath(build.project.generic_string(), "Phone"), profile));
			build.log = RunCommand("\"" + EditorExecutable() + "\" --project \"" + build.project.generic_string() + "\" --build Phone", build.exitCode);
			build.package = build.project / "Builds" / "Phone" / "PocketGradle.apk";
			return build;
		}
		struct WebPlayerBuild {
			bool attempted = false;
			str skip;
			str log;
			str rebuildLog;
			int exitCode = -1;
			int rebuildExitCode = -1;
			std::filesystem::path project;
			std::filesystem::path folder;

			~WebPlayerBuild() {
				std::error_code ec;
				if (!project.empty()) {
					std::filesystem::remove_all(project.parent_path(), ec);
				}
			}
		};

		const WebPlayerBuild& BuildWebPlayer(bool symbols = false, bool caching = true) const {
			static WebPlayerBuild builds[3];
			const bool second = symbols && _config != "Debug";
			WebPlayerBuild& build = builds[!caching ? 2 : (second ? 1 : 0)];
			if (build.attempted) {
				return build;
			}
			build.attempted = true;
			const std::string_view host = SLT_TEST_HOST_TARGET;
			if (host != "Windows" && host != "Linux" && host != "MacOS") {
				build.skip = "Web builds need a Windows, Linux, or macOS host";
				return build;
			}
			if (!WebToolchain::DiscoverInCheckout().IsComplete()) {
				build.skip = "Web tools are missing";
				return build;
			}
			BuildProfileOps::StaticSDKProbe probe;
			BuildProfileOps::FindStaticSDKRoot(probe, WebTarget::Triple);
			if (probe.root.empty()) {
				build.skip = "no static SDK built for Web";
				return build;
			}
			const u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
			build.project = std::filesystem::temp_directory_path() / ("shalltear_web_player_" + std::to_string(stamp)) / "PagedProbe";
			std::filesystem::create_directories(build.project / "Assets");
			Config projectFile;
			projectFile.SetString("Project", "name", "PagedProbe");
			EXPECT_TRUE(projectFile.Save(Path(build.project.generic_string() + "/Project.ini")));
			BuildProfile profile;
			profile.name = "Page";
			profile.target = str(WebTarget::Id);
			profile.SetList("scenes", Vector<str>{});
			profile.SetString("configuration", _config);
			if (second) {
				profile.SetString("copyDebugSymbols", "true");
			}
			if (!caching) {
				profile.SetString("dataCaching", "false");
			}
			EXPECT_TRUE(BuildProfileOps::SaveProfile(BuildProfileOps::GetProfilePath(build.project.generic_string(), "Page"), profile));
			const str command = "\"" + EditorExecutable() + "\" --project \"" + build.project.generic_string() + "\" --build Page";
			build.log = RunCommand(command, build.exitCode);
			if (build.exitCode == 0 && !second && caching) {
				build.rebuildLog = RunCommand(command, build.rebuildExitCode);
			}
			build.folder = build.project / "Builds" / "Page";
			return build;
		}
	private:
		static str ReadPackageLinkMode(const str& sdkRoot) {
			for (const char* relative : {"ShalltearConfig.cmake", "Lib/cmake/Shalltear/ShalltearConfig.cmake"}) {
				std::filesystem::path candidate = std::filesystem::path(sdkRoot) / relative;
				std::ifstream file(candidate);
				if (!file) {
					continue;
				}
				str text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
				size_t at = text.find("set(SHALLTEAR_LINK_MODE \"");
				if (at == str::npos) {
					continue;
				}
				at += std::strlen("set(SHALLTEAR_LINK_MODE \"");
				size_t end = text.find('"', at);
				return end == str::npos ? str() : text.substr(at, end - at);
			}
			return {};
		}

		str _sdkRoot;
		str _cmakePath;
		std::filesystem::path _engineAssets;
	};

	class WebLoaderTest : public PlayerBuildIntegrationTest {
	protected:
		str RunPage(const std::filesystem::path& folder, std::string_view options, int& exitCode) const {
			const str checkout = WebToolchain::FindCheckout();
			const str command = std::format("\"{}\" \"{}/Scripts/web_run.py\" \"{}\" --browser cft --timeout 120 --log \"{}/web-loader.log\" {}",
											WebToolchain::FindPython(WebToolchain::DiscoverInCheckout()), checkout, folder.generic_string(), Root(), options);
			return RunCommand(command, exitCode);
		}

		static str BrowserSkip() {
			bool browser = false;
			std::error_code ec;
			const std::filesystem::path chrome = std::filesystem::path(WebToolchain::FindCheckout()) / "External" / "Prebuilt" / "web" / "chrome";
			for (std::filesystem::directory_iterator it(chrome, ec), end; !ec && it != end; it.increment(ec)) {
				browser = browser || std::filesystem::is_regular_file(it->path() / ".fetched", ec);
			}
			if (!browser) {
				return "no Chrome for Testing (python Scripts/fetch_prebuilt.py --web-test)";
			}
			return std::string_view(SLT_TEST_HOST_TARGET) == "Linux" ? str("Linux Chrome for Testing presents no WebGPU canvas from SwiftShader") : str();
		}

		std::filesystem::path CopyFolder(const std::filesystem::path& from, std::string_view name) const {
			const std::filesystem::path to = std::filesystem::path(Root()) / str(name);
			std::error_code ec;
			std::filesystem::remove_all(to, ec);
			std::filesystem::copy(from, to, std::filesystem::copy_options::recursive, ec);
			EXPECT_FALSE(ec) << ec.message();
			return to;
		}

		static bool WritePage(const std::filesystem::path& folder, std::string_view name, std::string_view from, std::string_view to) {
			str page = ReadAllBytes(folder / "index.html");
			const size_t at = page.find(from);
			if (at == str::npos) {
				return false;
			}
			page.replace(at, from.size(), to);
			std::ofstream(folder / str(name), std::ios::binary) << page;
			return true;
		}

		static Vector<u32> ContentRequests(const str& output) {
			Vector<u32> counts{GetMemoryResource(MemTag::Editor)};
			std::istringstream lines(output);
			for (str line; std::getline(lines, line);) {
				if (line.starts_with("[web_run] open ")) {
					counts.push_back(0);
				} else if (line.starts_with("[web_run] GET ") && line.find(".slpak 200") != str::npos) {
					if (counts.empty()) {
						counts.push_back(0);
					}
					++counts.back();
				}
			}
			return counts;
		}

		static u32 Count(const str& output, std::string_view needle) {
			u32 count = 0;
			for (size_t at = output.find(needle); at != str::npos; at = output.find(needle, at + needle.size())) {
				++count;
			}
			return count;
		}

		static Vector<str> SessionLines(const str& output, std::string_view prefix) {
			Vector<str> found{GetMemoryResource(MemTag::Editor)};
			std::istringstream lines(output);
			for (str line; std::getline(lines, line);) {
				if (!line.empty() && line.back() == '\r') {
					line.pop_back();
				}
				if (line.starts_with(prefix)) {
					found.push_back(line.substr(prefix.size()));
				}
			}
			return found;
		}
	};

} // anonymous namespace

TEST_F(PlayerBuildIntegrationTest, PipelineRunsStaticPlayer) {
	RHI::DeviceDesc deviceDesc;
	RHI::Device* device = RHI::Device::Create(deviceDesc);
	if (!device) {
		GTEST_SKIP() << "no Vulkan device that can present";
	}
	RHI::Device::Destroy(device);

	Config projectFile;
	projectFile.SetString("Project", "name", "PlayerProbe");
	ASSERT_TRUE(projectFile.Save(Path(Root() + "/Project.ini")));

	ScriptProjectOps::ScaffoldOptions scaffoldOptions;
	scaffoldOptions.moduleName = "PlayerProbe";
	scaffoldOptions.sdkRoot = SDKRoot();
	scaffoldOptions.editorExecutable = ScriptProjectOps::GetEditorExecutablePath();
	ScriptProjectOps::ScaffoldResult scaffolded;
	ASSERT_TRUE(ScriptProjectOps::ScaffoldScriptProject(Root(), scaffoldOptions, scaffolded));

	str gitignore = FileSystem::ReadTextFile(Path(Root() + "/.gitignore"), MemTag::Editor);
	EXPECT_NE(gitignore.find("/Builds/"), str::npos) << gitignore;

	ASSERT_TRUE(FileSystem::WriteTextFile(Path(Root() + "/ProjectSettings.ini"),
										  str("[Graphics]\nadapter = 99\n")));

	str source = FileSystem::ReadTextFile(Path(Root() + "/Source/ExampleComponent.cpp"), MemTag::Editor);
	ASSERT_FALSE(source.empty());
	source = StringUtil::Replace(source, "#include \"ExampleComponent.h\"",
								 "#include \"ExampleComponent.h\"\n#include \"Game/BuildStamp.h\"");
	ASSERT_NE(source.find("Game/BuildStamp.h"), str::npos) << source;
	source = StringUtil::Replace(source, "SLT_LOG_INFO(\"PlayerProbe\", \"ExampleComponent enabled\");",
								 str("SLT_LOG_INFO(\"PlayerProbe\", \"") + PLAYER_MARKER +
									 " isPlayer={} target={} number={} version={} profile={}\", "
									 "BuildStamp::IsPlayer, BuildStamp::TargetId, BuildStamp::Number, "
									 "BuildStamp::Version, BuildStamp::ProfileName);");
	ASSERT_NE(source.find(PLAYER_MARKER), str::npos) << source;
	WriteFile("Source/ExampleComponent.cpp", source);

	WriteFile("Assets/UI/Hud.slss", HUD_SHEET);
	WriteFile("Assets/UI/HudSlot.slxml", HUD_SLOT_DOCUMENT);
	WriteFile("Assets/UI/Hud.slxml", HUD_DOCUMENT);
	WriteFile("Assets/Strings.csv", "key,en\ngreeting,Hello\n");
	WriteFile("Assets/Data.csv", "id,value\n1,2\n");
	WriteFile("Source/HudComponent.h", HUD_COMPONENT_HEADER);
	WriteFile("Source/HudComponent.cpp", HUD_COMPONENT_SOURCE);

	WriteFile("Source/PotionConfig.h", POTION_CONFIG_HEADER);
	WriteFile("Source/PotionConfig.cpp", POTION_CONFIG_SOURCE);
	WriteFile("Source/PotionDrinker.h", POTION_DRINKER_HEADER);
	WriteFile("Source/PotionDrinker.cpp", POTION_DRINKER_SOURCE);

	WriteFile("Source/ExtensionProbe.cpp", EXTENSION_SOURCE);

	CompileService service;
	service.RefreshToolchain();
	if (!RunCompile(service)) {
		str diagnostics;
		for (const CompilerDiagnostic& diagnostic : service.GetDiagnostics()) {
			diagnostics += diagnostic.raw + "\n";
		}
		FAIL() << diagnostics;
	}

	str modulePath = ScriptProjectOps::GetModuleBinaryPath(Root(), _config);
	ModuleHandle module = ModuleSystem::Load(Path(modulePath));
	ASSERT_TRUE(ModuleSystem::IsLoaded(module));

	const TypeInfo* probeType = TypeRegistry::FindType(StringHash("ExampleComponent"));
	ASSERT_NE(probeType, nullptr);

	const TypeInfo* hudType = TypeRegistry::FindType(StringHash("HudComponent"));
	ASSERT_NE(hudType, nullptr);

	std::error_code sceneDirEc;
	std::filesystem::create_directories(_root / "Assets" / "Scenes", sceneDirEc);
	ASSERT_FALSE(sceneDirEc) << sceneDirEc.message();

	Handle<Scene> boot = SceneSystem::CreateScene("Boot");
	Handle<SceneObject> cameraObject = SceneSystem::CreateObject("Camera", boot);
	cameraObject.Get()->AddComponent<Camera>();
	SceneSystem::CreateObject("Sky", boot).Get()->AddComponent<Shalltear::Environment>();
	Handle<SceneObject> probeObject = SceneSystem::CreateObject("Probe", boot);
	ASSERT_TRUE(probeObject.Get()->AddComponent(probeType).IsValid());
	Handle<SceneObject> hudObject = SceneSystem::CreateObject("Hud", boot);
	Handle<Component> hudComponent = hudObject.Get()->AddComponent(hudType);
	ASSERT_TRUE(hudComponent.IsValid());

	{
		AssetDatabase::ScanProjectDirectory();
		Asset* hudDocument = AssetDatabase::LoadAsset(Path("project://Assets/UI/Hud.slxml"));
		ASSERT_NE(hudDocument, nullptr);
		const FieldInfo* field = FindField(hudType, StringHash("document"));
		ASSERT_NE(field, nullptr);
		ASSERT_NE(field->addrFn, nullptr);
		*reinterpret_cast<u64*>(field->addrFn(hudComponent.Get())) = hudDocument->GetInstanceId();
	}

	{
		const TypeInfo* potionType = TypeRegistry::FindType(StringHash("PotionConfig"));
		ASSERT_NE(potionType, nullptr);
		const TypeInfo* drinkerType = TypeRegistry::FindType(StringHash("PotionDrinker"));
		ASSERT_NE(drinkerType, nullptr);

		std::error_code dataDirEc;
		std::filesystem::create_directories(_root / "Assets" / "Data", dataDirEc);
		const Path potionPath("project://Assets/Data/Healing.potion");
		ASSERT_TRUE(AssetDatabase::CreateAsset(potionPath, StringHash("PotionConfig")).IsValid());
		Asset* potion = AssetDatabase::LoadAsset(potionPath);
		ASSERT_NE(potion, nullptr);
		const FieldInfo* heal = FindField(potionType, StringHash("healAmount"));
		const FieldInfo* name = FindField(potionType, StringHash("displayName"));
		ASSERT_TRUE(heal && heal->addrFn && name && name->addrFn);
		*reinterpret_cast<i32*>(heal->addrFn(potion)) = 42;
		*reinterpret_cast<str*>(name->addrFn(potion)) = "Elixir";
		AssetDatabase::SaveAsset(potion);

		Handle<Component> drinker = SceneSystem::CreateObject("Drinker", boot).Get()->AddComponent(drinkerType);
		ASSERT_TRUE(drinker.IsValid());
		const FieldInfo* field = FindField(drinkerType, StringHash("potion"));
		ASSERT_TRUE(field && field->addrFn);
		*reinterpret_cast<u64*>(field->addrFn(drinker.Get())) = potion->GetInstanceId();
	}

	ASSERT_TRUE(SceneSystem::SaveScene(boot, Path("project://Assets/Scenes/Boot.scene")));

	Handle<Scene> secret = SceneSystem::CreateScene("FinalBoss");
	SceneSystem::CreateObject("Spoiler", secret);
	ASSERT_TRUE(SceneSystem::SaveScene(secret, Path("project://Assets/Scenes/FinalBoss.scene")));

	Handle<Scene> standalone = SceneSystem::CreateScene("Standalone");
	SceneSystem::CreateObject("Camera", standalone).Get()->AddComponent<Camera>();
	ASSERT_TRUE(SceneSystem::SaveScene(standalone, Path("project://Assets/Scenes/Standalone.scene")));

	SceneSystem::UnloadScene(boot);
	SceneSystem::UnloadScene(secret);
	SceneSystem::UnloadScene(standalone);
	SceneSystem::EndFrame();
	AssetDatabase::ScanProjectDirectory();

	{
		GraphicsProfile* authored = New<GraphicsProfile>(MemTag::Asset);
		authored->msaa = 4;
		authored->tonemap = TonemapCurve::Neutral;
		ASSERT_TRUE(authored->Export(Path("project://Assets/High.slprofile")));
		Delete(authored);
	}
	AssetDatabase::ScanProjectDirectory();

	const Guid qualityProfileGuid = AssetDatabase::LookupGuid(Path("project://Assets/High.slprofile"));
	ASSERT_TRUE(qualityProfileGuid.IsValid());
	const Guid stringTableGuid = AssetDatabase::LookupGuid(Path("project://Assets/Strings.csv"));
	const Guid dataGuid = AssetDatabase::LookupGuid(Path("project://Assets/Data.csv"));
	ASSERT_TRUE(stringTableGuid.IsValid());
	ASSERT_TRUE(dataGuid.IsValid());

	ASSERT_TRUE(FileSystem::WriteTextFile(Path(Root() + "/ProjectSettings.ini"),
										  str("[Graphics]\nadapter = 99\nqualityProfiles = ") +
											  qualityProfileGuid.ToString() + "\nqualityLevel = 0\n"));

	Settings::Initialize(Settings::GetDefaultPaths());

	WriteProfile("Windows", SLT_TEST_HOST_TARGET, {"Assets/Scenes/Boot.scene"},
				 {{"version", "1.0.0"}, {"buildNumber", "${AUTO}"}});

	BuildResult result = Build({"Windows"});
	ASSERT_EQ(result.profiles.size(), 1u);
	ASSERT_EQ(result.profiles[0].outcome, BuildOutcome::Succeeded) << DescribeFailure(result);
	u32 notTables = 0;
	for (const BuildIssue& issue : result.profiles[0].issues) {
		if (issue.severity == BuildIssueSeverity::Warning &&
			issue.message == "'project://Assets/Data.csv' isn't a string table (not cooked)") {
			++notTables;
		}
	}
	EXPECT_EQ(notTables, 1u);

	EXPECT_EQ(result.profiles[0].buildNumber, 1u);

	std::filesystem::path staging = _root / "Builds" / "Windows";
	EXPECT_EQ(result.profiles[0].outputPath, staging.generic_string());

	std::filesystem::path playerExe = StagedPlayerExe(staging, "PlayerProbe");
	ASSERT_TRUE(std::filesystem::exists(playerExe)) << playerExe.generic_string();
	std::printf("[player] PlayerProbe.exe %llu B\n", static_cast<unsigned long long>(std::filesystem::file_size(playerExe)));

	EXPECT_TRUE(std::filesystem::exists(std::filesystem::path(modulePath)));

	const std::filesystem::path stagedPak = StagedContentPak(staging, "PlayerProbe");
	EXPECT_TRUE(std::filesystem::exists(stagedPak));
	EXPECT_FALSE(std::filesystem::exists(staging / "Boot.json"));

	{
		PakReader shipped;
		str packageError;
		ASSERT_TRUE(shipped.Mount(Path(stagedPak.generic_string()), packageError))
			<< packageError;
		const PakSuperblock& sb = shipped.GetSuperblock();
		std::printf("[cook] Content.slpak %llu B, payload %llu B, %u regions, %u pages, %u assets\n",
					static_cast<unsigned long long>(sb.fileSize), static_cast<unsigned long long>(sb.payloadSize),
					sb.regionCount, sb.pageCount, sb.assetCount);
		EXPECT_GT(sb.regionCount, 0u);
		for (u32 i = 0; i < sb.regionCount; ++i) {
			const PakRegion* region = shipped.GetRegion(i);
			ASSERT_NE(region, nullptr);
			EXPECT_EQ(region->codec, static_cast<u8>(PakCodec::None));
		}

		EXPECT_EQ(shipped.GetDocument(PakDocumentKind::ProjectSettings),
				  FileSystem::ReadTextFile(Path(Root() + "/ProjectSettings.ini"), MemTag::Editor));
		EXPECT_FALSE(shipped.GetDocument(PakDocumentKind::BootManifest).empty());

		{
			str reportPath = BuildPipeline::GetCookReportPath(Root(), "Windows");
			str reportJSON = FileSystem::ReadTextFile(Path(reportPath), MemTag::Editor);
			ASSERT_FALSE(reportJSON.empty()) << reportPath;

			CookOps::CookReport report;
			str reportError;
			ASSERT_TRUE(CookOps::ReadReportJSON(reportJSON, report, reportError)) << reportError;

			EXPECT_EQ(report.fileBytes, sb.fileSize);
			EXPECT_EQ(report.fileBytes, std::filesystem::file_size(stagedPak));
			EXPECT_EQ(report.tocBytes, sb.tocSizeRaw);
			EXPECT_EQ(report.payloadBytes, sb.payloadSize);
			EXPECT_EQ(report.regionCount, sb.regionCount);
			EXPECT_EQ(report.pageCount, sb.pageCount);
			ASSERT_EQ(report.assets.size(), sb.assetCount);
			EXPECT_EQ(report.profileName, "Windows");
			EXPECT_GE(report.candidateCount, report.assets.size());

			for (u32 i = 0; i < sb.assetCount; ++i) {
				const PakAssetEntry* entry = shipped.GetAsset(i);
				ASSERT_NE(entry, nullptr);
				EXPECT_EQ(report.assets[i].guid, entry->guid) << "report row " << i << ' ' << i;
				EXPECT_EQ(report.assets[i].descriptorBytes, entry->descSize);
			}

			u32 roots = 0;
			for (const CookOps::CookReportAsset& line : report.assets) {
				roots += line.isRoot ? 1u : 0u;
			}
			EXPECT_GE(roots, AssetDatabase::GetEngineBuiltinRoots().size() + 1);

			{
				const CookOps::CookReportAsset* profileRow = nullptr;
				for (const CookOps::CookReportAsset& line : report.assets) {
					if (line.guid == qualityProfileGuid) {
						profileRow = &line;
					}
				}
				ASSERT_NE(profileRow, nullptr);
				EXPECT_TRUE(profileRow->isRoot);
				EXPECT_TRUE(profileRow->rootPath.empty());
			}

			{
				const CookOps::CookReportAsset* tableRow = nullptr;
				for (const CookOps::CookReportAsset& line : report.assets) {
					if (line.guid == stringTableGuid) {
						tableRow = &line;
					}
					EXPECT_NE(line.guid, dataGuid);
				}
				ASSERT_NE(tableRow, nullptr);
				EXPECT_TRUE(tableRow->isRoot);
			}
		}
	}

	EXPECT_FALSE(std::filesystem::exists(staging / "Assets"));

	EXPECT_FALSE(std::filesystem::exists(staging / ".assets.db"));
	{
		u32 sidecars = 0;
		std::error_code walkEc;
		for (std::filesystem::recursive_directory_iterator it(staging, walkEc), end; !walkEc && it != end;
			 it.increment(walkEc)) {
			if (it->is_regular_file(walkEc) && it->path().extension() == ".meta") {
				++sidecars;
			}
		}
		EXPECT_EQ(sidecars, 0u);
	}

	EXPECT_FALSE(std::filesystem::exists(staging / "dxcompiler.dll"));

	EXPECT_FALSE(std::filesystem::exists(staging / "EngineAssets"));

	EXPECT_FALSE(std::filesystem::exists(staging / "ProjectSettings.ini"));

	{
		std::filesystem::path notices = StagedNotices(staging, "PlayerProbe");
		ASSERT_TRUE(std::filesystem::exists(notices));
		std::ifstream stream(notices, std::ios::binary);
		const str text{std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
		EXPECT_NE(text.find("FreeType"), str::npos);
		EXPECT_NE(text.find("Inter"), str::npos);
		EXPECT_EQ(text.find("ufbx"), str::npos);
	}

	str artifactKind;
	EXPECT_TRUE(TestPlatform::IsArtifactKind(playerExe.generic_string(), true, artifactKind)) << artifactKind;
	EXPECT_TRUE(TestPlatform::ReadsTextAsUTF8(playerExe.generic_string(), artifactKind)) << artifactKind;
	EXPECT_EQ(TestPlatform::FindForeignDependency(playerExe.generic_string()), "");

	int exitCode = 0;
	str playerLog = RunCommand("\"" + playerExe.generic_string() + "\" --frames 8", exitCode);
	ASSERT_EQ(exitCode, 0) << playerLog;

	EXPECT_NE(playerLog.find("forced adapter idx 99"), str::npos) << playerLog;

	EXPECT_NE(playerLog.find(PLAYER_MARKER), str::npos) << playerLog;

	auto expectGameExtensions = [](const str& log) {
		const size_t registered = log.find(str(EXTENSION_MARKER) + " registered owned=yes");
		EXPECT_NE(registered, str::npos) << log;
		EXPECT_LT(registered, log.find(PLAYER_MARKER)) << log;
		EXPECT_EQ(log.find(str(EXTENSION_MARKER) + " registered", registered + 1), str::npos) << log;
		const size_t ready = log.find(str(EXTENSION_MARKER) + " ready");
		ASSERT_NE(ready, str::npos) << log;
		EXPECT_LT(registered, ready) << log;
		EXPECT_LT(ready, log.find(PLAYER_MARKER)) << log;
		EXPECT_EQ(log.find(str(EXTENSION_MARKER) + " ready", ready + 1), str::npos) << log;
		EXPECT_NE(log.find(str(EXTENSION_MARKER) + " stage"), str::npos) << log;
	};
	expectGameExtensions(playerLog);

	EXPECT_EQ(playerLog.find("unloaded type"), str::npos) << playerLog;

	EXPECT_NE(playerLog.find(str(DATA_MARKER) + " heal=42 name='Elixir'"), str::npos) << playerLog;

	EXPECT_NE(playerLog.find(str(HUD_MARKER) + " built"), str::npos) << playerLog;

	EXPECT_NE(playerLog.find("score='Score 0'"), str::npos) << playerLog;
	EXPECT_NE(playerLog.find("title='Shalltear'"), str::npos) << playerLog;

	EXPECT_NE(playerLog.find(std::format("laid-out width={} height={}", HUD_SHEET_WIDTH, HUD_INLINE_HEIGHT)),
			  str::npos)
		<< playerLog;

	EXPECT_NE(playerLog.find("pause-kids=1"), str::npos) << playerLog;

	EXPECT_EQ(playerLog.find("quads=0"), str::npos) << playerLog;

	BuildResult rebuilt = Build({"Windows"});
	ASSERT_EQ(rebuilt.profiles.size(), 1u);
	ASSERT_EQ(rebuilt.profiles[0].outcome, BuildOutcome::Succeeded) << DescribeFailure(rebuilt);
	EXPECT_EQ(rebuilt.profiles[0].buildNumber, 2u);

	str secondLog = RunCommand("\"" + playerExe.generic_string() + "\" --frames 8", exitCode);
	ASSERT_EQ(exitCode, 0) << secondLog;
	EXPECT_NE(secondLog.find(PLAYER_MARKER), str::npos) << secondLog;
	EXPECT_EQ(secondLog.find("could not be resolved"), str::npos) << secondLog;
	EXPECT_NE(secondLog.find("number=2"), str::npos) << secondLog;

	str lostLog = RunCommand("\"" + playerExe.generic_string() + "\" --frames 12 --lose-device 4", exitCode);
	ASSERT_EQ(exitCode, 0) << lostLog;
	EXPECT_NE(lostLog.find("device loss simulated"), str::npos) << lostLog;
	EXPECT_NE(lostLog.find("device rebuilt in"), str::npos) << lostLog;
	EXPECT_EQ(lostLog.find("Recreate it"), str::npos) << lostLog;
	EXPECT_NE(lostLog.find(PLAYER_MARKER), str::npos) << lostLog;
	auto errors = [](const str& log) {
		size_t count = 0;
		for (size_t at = log.find("[ERROR]"); at != str::npos; at = log.find("[ERROR]", at + 1)) {
			++count;
		}
		return count;
	};
	EXPECT_EQ(errors(lostLog), errors(secondLog)) << lostLog;
	auto memoryReport = [](const str& log) {
		const size_t from = log.find("MEMORY REPORT");
		const size_t total = log.find("TOTAL", from);
		return from == str::npos || total == str::npos ? str() : log.substr(from, log.find('\n', total) - from);
	};
	EXPECT_FALSE(memoryReport(lostLog).empty()) << lostLog;
	EXPECT_EQ(memoryReport(lostLog), memoryReport(secondLog));

	str blindLog = RunCommand("\"" + playerExe.generic_string() + "\" --frames 12 --lose-device 4 --fail-rebuilds 1000", exitCode);
	ASSERT_EQ(exitCode, 0) << blindLog;
	EXPECT_NE(blindLog.find("couldn't rebuild device (simulated, 1 attempt(s) in 0 s). Retrying"), str::npos) << blindLog;
	EXPECT_EQ(blindLog.find("device rebuilt in"), str::npos) << blindLog;
	EXPECT_NE(blindLog.find(PLAYER_MARKER), str::npos) << blindLog;
	EXPECT_EQ(errors(blindLog), errors(secondLog)) << blindLog;
	EXPECT_EQ(memoryReport(blindLog), memoryReport(secondLog));

	str ninjaFile = FileSystem::ReadTextFile(
		Path(BuildPipeline::GetIntermediateDirectory(Root(), "Windows") + "/build.ninja"), MemTag::Editor);
	ASSERT_FALSE(ninjaFile.empty());
	constexpr std::string_view WholeArchive = "/WHOLEARCHIVE:";
	constexpr std::string_view GnuWholeArchive = "-Wl,--whole-archive ";
	constexpr std::string_view AppleForceLoad = "-Wl,-force_load,";
	size_t at = ninjaFile.find(WholeArchive);
	if (at != str::npos) {
		at += WholeArchive.size();
	} else if ((at = ninjaFile.find(GnuWholeArchive)) != str::npos) {
		at += GnuWholeArchive.size();
	} else {
		at = ninjaFile.find(AppleForceLoad);
		ASSERT_NE(at, str::npos);
		at += AppleForceLoad.size();
	}
	size_t end = ninjaFile.find_first_of("\" \r\n", at);
	str archivePath = ninjaFile.substr(at, end == str::npos ? str::npos : end - at);
	str archiveBytes = FileSystem::ReadTextFile(Path(archivePath), MemTag::Editor);
	EXPECT_NE(archiveBytes.find(PLAYER_MARKER), str::npos);

	EXPECT_NE(playerLog.find("isPlayer=true"), str::npos) << playerLog;
	EXPECT_NE(playerLog.find("target=" SLT_TEST_HOST_TARGET " "), str::npos) << playerLog;
	EXPECT_NE(playerLog.find("number=1"), str::npos) << playerLog;
	EXPECT_NE(playerLog.find("version=1.0.0"), str::npos) << playerLog;
	EXPECT_NE(playerLog.find("profile=Windows"), str::npos) << playerLog;

	EXPECT_NE(playerLog.find("PlayerProbe 1.0.0 (build 1"), str::npos) << playerLog;

	size_t reportAt = playerLog.find("MEMORY REPORT");
	ASSERT_NE(reportAt, str::npos) << playerLog;
	EXPECT_EQ(playerLog.find("Editor", reportAt), str::npos) << playerLog.substr(reportAt);

	std::ifstream binary(playerExe, std::ios::binary);
	str bytes((std::istreambuf_iterator<char>(binary)), std::istreambuf_iterator<char>());
	EXPECT_EQ(bytes.find("Shalltear Editor - "), str::npos);

	{
		std::error_code ec;
		std::filesystem::remove_all(staging / "Logs", ec);
		std::filesystem::remove_all(staging / "Library", ec);

		ASSERT_TRUE(TestPlatform::DenyDirectoryWrites(staging.generic_string()));

		{
			std::ofstream probe(staging / "acl-probe.tmp");
			bool writable = probe.is_open();
			probe.close();
			std::filesystem::remove(staging / "acl-probe.tmp", ec);
			if (writable) {
				TestPlatform::AllowDirectoryWrites(staging.generic_string());
				GTEST_FAIL();
			}
		}

		str readOnlyLog = RunCommand("\"" + playerExe.generic_string() + "\" --frames 8", exitCode);

		TestPlatform::AllowDirectoryWrites(staging.generic_string());

		ASSERT_EQ(exitCode, 0) << readOnlyLog;

		EXPECT_NE(readOnlyLog.find(PLAYER_MARKER), str::npos) << readOnlyLog;
		EXPECT_EQ(readOnlyLog.find("could not be resolved"), str::npos) << readOnlyLog;

		EXPECT_EQ(readOnlyLog.find("quads=0"), str::npos) << readOnlyLog;
		EXPECT_NE(readOnlyLog.find(str(HUD_MARKER) + " built"), str::npos) << readOnlyLog;

		EXPECT_EQ(readOnlyLog.find("dxcompiler.dll is unavailable"), str::npos) << readOnlyLog;

		EXPECT_FALSE(std::filesystem::exists(staging / "Library"));
		EXPECT_FALSE(std::filesystem::exists(staging / "Logs"));
		EXPECT_FALSE(std::filesystem::exists(staging / "Assets"));
		EXPECT_FALSE(std::filesystem::exists(staging / ".assets.db"));
		(void)ec;
	}

	{
		std::filesystem::path packagePath = StagedContentPak(staging, "PlayerProbe");
		str originalBytes;
		{
			std::ifstream in(packagePath, std::ios::binary);
			ASSERT_TRUE(in.is_open()) << packagePath.generic_string();
			originalBytes.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
		}
		ASSERT_GT(originalBytes.size(), sizeof(PakSuperblock)) << packagePath.generic_string();

		str stampedBytes = originalBytes;
		PakSuperblock sb{};
		std::memcpy(&sb, stampedBytes.data(), sizeof(PakSuperblock));
		const u64 readerBuild = sb.engineHash;
		sb.engineHash ^= 0xA5A5A5A5ull;
		const u64 cookedBy = sb.engineHash;
		sb.crc32c = PakCrc32c(&sb, 4092);
		std::memcpy(stampedBytes.data(), &sb, sizeof(PakSuperblock));
		{
			std::ofstream out(packagePath, std::ios::binary | std::ios::trunc);
			ASSERT_TRUE(out.is_open());
			out.write(stampedBytes.data(), static_cast<std::streamsize>(stampedBytes.size()));
		}

		str refusedLog = RunCommand("\"" + playerExe.generic_string() + "\" --frames 8", exitCode);

		{
			std::ofstream out(packagePath, std::ios::binary | std::ios::trunc);
			ASSERT_TRUE(out.is_open());
			out.write(originalBytes.data(), static_cast<std::streamsize>(originalBytes.size()));
		}

		EXPECT_NE(exitCode, 0) << refusedLog;

		EXPECT_NE(refusedLog.find(std::format("{:016x}", cookedBy)), str::npos) << refusedLog;
		EXPECT_NE(refusedLog.find(std::format("{:016x}", readerBuild)), str::npos) << refusedLog;
		EXPECT_NE(refusedLog.find("CONFIGURE time"), str::npos) << refusedLog;

		EXPECT_EQ(refusedLog.find("WindowSystem initialized"), str::npos) << refusedLog;
		EXPECT_EQ(refusedLog.find("[Graphics]"), str::npos) << refusedLog;

		EXPECT_EQ(refusedLog.find("could not be resolved"), str::npos) << refusedLog;

		{
			PakReader restored;
			str restoreError;
			ASSERT_TRUE(restored.Mount(Path(packagePath.generic_string()), restoreError)) << restoreError;
		}
	}

	WriteProfile("Windows Server", SLT_TEST_HOST_TARGET "Server", {"Assets/Scenes/Boot.scene"},
				 {{"version", "1.0.0"}, {"buildNumber", "${AUTO}"}});

	BuildResult serverResult = Build({"Windows Server"});
	ASSERT_EQ(serverResult.profiles.size(), 1u);
	ASSERT_EQ(serverResult.profiles[0].outcome, BuildOutcome::Succeeded) << DescribeFailure(serverResult);

	EXPECT_EQ(serverResult.profiles[0].buildNumber, 1u);

	std::filesystem::path serverExe = _root / "Builds" / "Windows Server" / "PlayerProbeServer" SLT_TEST_PLAYER_SUFFIX;
	ASSERT_TRUE(std::filesystem::exists(serverExe)) << serverExe.generic_string();
	EXPECT_NE(serverExe.filename(), playerExe.filename());

	EXPECT_TRUE(TestPlatform::IsArtifactKind(serverExe.generic_string(), false, artifactKind)) << artifactKind;
	EXPECT_TRUE(TestPlatform::ReadsTextAsUTF8(serverExe.generic_string(), artifactKind)) << artifactKind;
	EXPECT_EQ(TestPlatform::FindForeignDependency(serverExe.generic_string()), "");

	str serverLog = RunCommand("\"" + serverExe.generic_string() + "\" --frames 4", exitCode);
	ASSERT_EQ(exitCode, 0) << serverLog;

	EXPECT_NE(serverLog.find(PLAYER_MARKER), str::npos) << serverLog;
	EXPECT_EQ(serverLog.find("could not be resolved"), str::npos) << serverLog;
	EXPECT_NE(serverLog.find("headless"), str::npos) << serverLog;
	EXPECT_NE(serverLog.find("target=" SLT_TEST_HOST_TARGET "Server"), str::npos) << serverLog;
	expectGameExtensions(serverLog);

	EXPECT_EQ(serverLog.find("WindowSystem initialized"), str::npos) << serverLog;
	EXPECT_EQ(serverLog.find("[Graphics]"), str::npos) << serverLog;

	{
		Guid hudGuid = AssetDatabase::LookupGuid(Path("project://Assets/UI/Hud.slxml"));
		ASSERT_TRUE(hudGuid.IsValid());

		std::filesystem::path batchOutput = _root / "BatchBuilds";
		str withCodeLog = RunCommand("\"" + EditorExecutable() + "\" --project \"" + Root() +
										 "\" --build Windows --output \"" + batchOutput.generic_string() + "\"",
									 exitCode);
		ASSERT_EQ(exitCode, 0) << withCodeLog;

		EXPECT_EQ(withCodeLog.find("kept verbatim"), str::npos) << withCodeLog;

		PakReader batched;
		str batchError;
		std::filesystem::path batchPackage = StagedContentPak(batchOutput / "Windows", "PlayerProbe");
		ASSERT_TRUE(batched.Mount(Path(batchPackage.generic_string()), batchError)) << batchError;
		EXPECT_NE(batched.FindAsset(hudGuid), PAK_INVALID_INDEX) << withCodeLog;

		PakReader staged;
		str stagedError;
		ASSERT_TRUE(staged.Mount(Path(StagedContentPak(staging, "PlayerProbe").generic_string()), stagedError))
			<< stagedError;
		EXPECT_EQ(batched.GetSuperblock().assetCount, staged.GetSuperblock().assetCount) << withCodeLog;
	}

	std::filesystem::path contentOnly = _root / "ContentOnly";
	std::filesystem::create_directories(contentOnly / "Assets" / "Scenes");
	{
		Config contentProject;
		contentProject.SetString("Project", "name", "Standalone");
		ASSERT_TRUE(contentProject.Save(Path(contentOnly.generic_string() + "/Project.ini")));
	}
	std::error_code copyEc;
	for (const char* name : {"Standalone.scene", "Standalone.scene.meta"}) {
		std::filesystem::copy_file(_root / "Assets" / "Scenes" / name, contentOnly / "Assets" / "Scenes" / name,
								   std::filesystem::copy_options::overwrite_existing, copyEc);
		ASSERT_FALSE(copyEc) << "staging " << name << " failed: " << copyEc.message();
	}
	std::filesystem::copy_file(_root / ".assets.db", contentOnly / ".assets.db",
							   std::filesystem::copy_options::overwrite_existing, copyEc);
	ASSERT_FALSE(copyEc) << copyEc.message();
	ASSERT_FALSE(ScriptProjectOps::HasScriptProject(contentOnly.generic_string()));

	{
		BuildProfile profile;
		profile.name = "Windows";
		profile.target = SLT_TEST_HOST_TARGET;
		profile.SetList("scenes", Vector<str>{str("Assets/Scenes/Standalone.scene")});
		profile.SetString("configuration", _config);
		ASSERT_TRUE(BuildProfileOps::SaveProfile(
			BuildProfileOps::GetProfilePath(contentOnly.generic_string(), "Windows"), profile));
	}

	str batchLog = RunCommand("\"" + EditorExecutable() + "\" --project \"" + contentOnly.generic_string() +
								  "\" --list-profiles --build Windows",
							  exitCode);
	ASSERT_EQ(exitCode, 0) << batchLog;
	EXPECT_NE(batchLog.find("SUCCEEDED"), str::npos) << batchLog;
	EXPECT_NE(batchLog.find("1 profile(s)"), str::npos) << batchLog;

	EXPECT_TRUE(std::filesystem::exists(contentOnly / "Library" / "Player" / "Windows" / "CMakeLists.txt"));
	EXPECT_FALSE(std::filesystem::exists(contentOnly / "CMakeLists.txt"));

	std::filesystem::path standaloneExe = StagedPlayerExe(contentOnly / "Builds" / "Windows", "Standalone");
	ASSERT_TRUE(std::filesystem::exists(standaloneExe)) << batchLog;

	str standaloneLog = RunCommand("\"" + standaloneExe.generic_string() + "\" --frames 4", exitCode);
	EXPECT_EQ(exitCode, 0) << standaloneLog;
	EXPECT_EQ(standaloneLog.find("could not be resolved"), str::npos) << standaloneLog;

	str standaloneBytes = ReadAllBytes(standaloneExe);
	ASSERT_FALSE(standaloneBytes.empty());
	for (const char* typeName : {"TextureAsset", "UIDocumentAsset", "StyleSheetAsset"}) {
		EXPECT_NE(standaloneBytes.find(typeName), str::npos);
	}

	str missingLog = RunCommand("\"" + EditorExecutable() + "\" --project \"" + contentOnly.generic_string() +
									"\" --build NoSuchProfile",
								exitCode);
	EXPECT_NE(exitCode, 0) << missingLog;
}

namespace {

	bool CreatesDevice(str& outReason) {
		RHI::Device* device = RHI::Device::Create({}, &outReason);
		RHI::Device::Destroy(device);
		return device != nullptr;
	}

} // anonymous namespace

TEST_F(PlayerBuildIntegrationTest, TheCloseButtonEndsAShippedGame) {
	std::filesystem::path project = _root / "CloseProject";
	std::filesystem::create_directories(project / "Assets");
	{
		Config projectFile;
		projectFile.SetString("Project", "name", "CloseProbe");
		ASSERT_TRUE(projectFile.Save(Path(project.generic_string() + "/Project.ini")));
	}
	{
		BuildProfile profile;
		profile.name = "Windows";
		profile.target = SLT_TEST_HOST_TARGET;
		profile.SetList("scenes", Vector<str>{});
		profile.SetString("configuration", _config);
		ASSERT_TRUE(BuildProfileOps::SaveProfile(
			BuildProfileOps::GetProfilePath(project.generic_string(), "Windows"), profile));
	}

	int exitCode = 0;
	str buildLog = RunCommand(
		"\"" + EditorExecutable() + "\" --project \"" + project.generic_string() + "\" --build Windows", exitCode);
	ASSERT_EQ(exitCode, 0) << buildLog;
	std::filesystem::path playerExe = StagedPlayerExe(project / "Builds" / "Windows", "CloseProbe");
	ASSERT_TRUE(std::filesystem::exists(playerExe)) << buildLog;

	if (str reason; !CreatesDevice(reason)) {
		GTEST_SKIP() << "no Vulkan device (" << reason << ")";
	}
	struct Game {
		TestPlatform::LaunchedProcess* process = nullptr;
		~Game() { TestPlatform::Terminate(process); }
	} game;
	game.process = TestPlatform::Launch("\"" + playerExe.generic_string() + "\"");
	ASSERT_NE(game.process, nullptr);

	str windowsSeen;
	if (!TestPlatform::WaitForWindow(game.process, "CloseProbe", 30000, windowsSeen)) {
		GTEST_SKIP() << (windowsSeen.empty() ? str("\n    <none>") : windowsSeen);
	}

	i32 gameExitCode = 1;
	ASSERT_FALSE(TestPlatform::WaitForExit(game.process, 1500, gameExitCode));

	ASSERT_TRUE(TestPlatform::CloseWindow(game.process));

	ASSERT_TRUE(TestPlatform::WaitForExit(game.process, 60000, gameExitCode));
	EXPECT_EQ(gameExitCode, 0);
}

TEST_F(PlayerBuildIntegrationTest, PlayerSaysWhyItCannotStart) {
	if (!TestPlatform::ShowsErrorDialogs()) {
		GTEST_SKIP() << "no error dialogs on this host";
	}
	std::filesystem::path project = _root / "BlindProject";
	std::filesystem::create_directories(project / "Assets");
	{
		Config projectFile;
		projectFile.SetString("Project", "name", "BlindProbe");
		ASSERT_TRUE(projectFile.Save(Path(project.generic_string() + "/Project.ini")));
	}
	{
		BuildProfile profile;
		profile.name = "Windows";
		profile.target = SLT_TEST_HOST_TARGET;
		profile.SetList("scenes", Vector<str>{});
		profile.SetString("configuration", _config);
		ASSERT_TRUE(BuildProfileOps::SaveProfile(BuildProfileOps::GetProfilePath(project.generic_string(), "Windows"), profile));
	}
	int exitCode = 0;
	const str buildLog = RunCommand("\"" + EditorExecutable() + "\" --project \"" + project.generic_string() + "\" --build Windows", exitCode);
	ASSERT_EQ(exitCode, 0) << buildLog;
	const std::filesystem::path folder = project / "Builds" / "Windows";
	const str player = "\"" + (folder / "BlindProbe" SLT_TEST_PLAYER_SUFFIX).generic_string() + "\"";

	bool blind = false;
	{
		DeviceLossTest::ScopedMissingDriver missing;
		str reason;
		blind = !CreatesDevice(reason);
		if (blind) {
			const TestPlatform::DialogRun run = TestPlatform::RunUntilErrorDialog(player, 60000);
			ASSERT_TRUE(run.exited);
			EXPECT_EQ(run.exitCode, 1);
			EXPECT_EQ(run.dialogs, 1u);
			EXPECT_EQ(run.title, "BlindProbe");
			EXPECT_EQ(run.text, "The graphics driver can't run this game. Update the graphics driver.\n\n" + reason);
			EXPECT_EQ(run.windows, "");

			const TestPlatform::DialogRun testRun = TestPlatform::RunUntilErrorDialog(player + " --frames 4", 60000);
			ASSERT_TRUE(testRun.exited);
			EXPECT_EQ(testRun.exitCode, 0);
			EXPECT_EQ(testRun.dialogs, 0u) << testRun.text;
		}
	}

	ASSERT_TRUE(std::filesystem::remove(folder / "Data" / "Content.slpak"));
	const TestPlatform::DialogRun broken = TestPlatform::RunUntilErrorDialog(player, 60000);
	ASSERT_TRUE(broken.exited);
	EXPECT_EQ(broken.exitCode, 1);
	EXPECT_EQ(broken.dialogs, 1u);
	EXPECT_EQ(broken.title, "BlindProbe" SLT_TEST_PLAYER_SUFFIX);
	EXPECT_EQ(broken.text.find("The game's files are missing/damaged. Install the game again.\n\n"), 0u) << broken.text;
	EXPECT_NE(broken.text.find("Data/Content.slpak"), str::npos) << broken.text;
	EXPECT_EQ(broken.windows, "");

	const TestPlatform::DialogRun brokenTestRun = TestPlatform::RunUntilErrorDialog(player + " --frames 4", 60000);
	ASSERT_TRUE(brokenTestRun.exited);
	EXPECT_EQ(brokenTestRun.exitCode, 1);
	EXPECT_EQ(brokenTestRun.dialogs, 0u) << brokenTestRun.text;
	if (!blind) {
		GTEST_SKIP() << "Vulkan loader ignores driver overrides in this process";
	}
}

TEST_F(PlayerBuildIntegrationTest, EditorSaysWhyItCannotStart) {
	if (!TestPlatform::ShowsErrorDialogs()) {
		GTEST_SKIP() << "no error dialogs on this host";
	}
	DeviceLossTest::ScopedMissingDriver missing;
	str reason;
	if (CreatesDevice(reason)) {
		GTEST_SKIP() << "Vulkan loader ignores driver overrides in this process";
	}
	const TestPlatform::DialogRun run = TestPlatform::RunUntilErrorDialog("\"" + EditorExecutable() + "\"", 60000);
	ASSERT_TRUE(run.exited);
	EXPECT_EQ(run.exitCode, 1);
	EXPECT_EQ(run.dialogs, 1u);
	EXPECT_EQ(run.title, "Shalltear");
	EXPECT_EQ(run.text, "The graphics driver can't run the editor. Update the graphics driver.\n\n" + reason);
	EXPECT_EQ(run.windows, "");
}

TEST_F(PlayerBuildIntegrationTest, LinkMatchesEnabledPackages) {
	constexpr const char* PACKAGE_MARKER = "SHALLTEAR_PACKAGE_PROBE";
	constexpr const char* PACKAGE_ID = "dev.shalltear.samplepackage";

	std::filesystem::path project = _root / "PackageProject";
	std::filesystem::create_directories(project / "Assets");
	{
		Config projectFile;
		projectFile.SetString("Project", "name", "PackageProbe");
		ASSERT_TRUE(projectFile.Save(Path(project.generic_string() + "/Project.ini")));
	}
	{
		BuildProfile profile;
		profile.name = "Windows";
		profile.target = SLT_TEST_HOST_TARGET;
		profile.SetList("scenes", Vector<str>{});
		profile.SetString("configuration", _config);
		ASSERT_TRUE(BuildProfileOps::SaveProfile(
			BuildProfileOps::GetProfilePath(project.generic_string(), "Windows"), profile));
	}

	int exitCode = 0;
	std::filesystem::path playerExe = StagedPlayerExe(project / "Builds" / "Windows", "PackageProbe");

	str disabledBuild = RunCommand(
		"\"" + EditorExecutable() + "\" --project \"" + project.generic_string() + "\" --build Windows", exitCode);
	ASSERT_EQ(exitCode, 0) << disabledBuild;
	ASSERT_TRUE(std::filesystem::exists(playerExe)) << disabledBuild;

	str disabledBytes = ReadAllBytes(playerExe);
	ASSERT_FALSE(disabledBytes.empty());
	EXPECT_EQ(disabledBytes.find(PACKAGE_MARKER), str::npos);

	str disabledRun = RunCommand("\"" + playerExe.generic_string() + "\" --frames 4", exitCode);
	EXPECT_EQ(exitCode, 0) << disabledRun;
	EXPECT_EQ(disabledRun.find(PACKAGE_MARKER), str::npos) << disabledRun;

	{
		Config settings;
		settings.SetString("Packages", "enabled", PACKAGE_ID);
		ASSERT_TRUE(settings.Save(Path(project.generic_string() + "/ProjectSettings.ini")));
	}

	str enabledBuild = RunCommand(
		"\"" + EditorExecutable() + "\" --project \"" + project.generic_string() + "\" --build Windows", exitCode);
	ASSERT_EQ(exitCode, 0) << enabledBuild;

	str enabledBytes = ReadAllBytes(playerExe);
	ASSERT_FALSE(enabledBytes.empty());
	EXPECT_NE(enabledBytes.find(PACKAGE_MARKER), str::npos) << enabledBuild;
	EXPECT_GT(enabledBytes.size(), disabledBytes.size());

	str enabledRun = RunCommand("\"" + playerExe.generic_string() + "\" --frames 4", exitCode);
	EXPECT_EQ(exitCode, 0) << enabledRun;
	EXPECT_NE(enabledRun.find(PACKAGE_MARKER), str::npos) << enabledRun;

	EXPECT_NE(enabledRun.find("runs=4"), str::npos) << enabledRun;

	EXPECT_NE(enabledRun.find("type=registered"), str::npos) << enabledRun;
	EXPECT_EQ(enabledRun.find("type=MISSING"), str::npos) << enabledRun;

	bool sawLiveDelta = false;
	for (size_t at = enabledRun.find("dt="); at != str::npos; at = enabledRun.find("dt=", at + 1)) {
		if (enabledRun.compare(at, 9, "dt=0.0000") != 0) {
			sawLiveDelta = true;
			break;
		}
	}
	EXPECT_TRUE(sawLiveDelta) << enabledRun;

	{
		BuildProfile profile;
		profile.name = "Server";
		profile.target = SLT_TEST_HOST_TARGET "Server";
		profile.SetList("scenes", Vector<str>{});
		profile.SetString("configuration", _config);
		ASSERT_TRUE(BuildProfileOps::SaveProfile(
			BuildProfileOps::GetProfilePath(project.generic_string(), "Server"), profile));
	}
	str serverBuild = RunCommand(
		"\"" + EditorExecutable() + "\" --project \"" + project.generic_string() + "\" --build Server", exitCode);
	ASSERT_EQ(exitCode, 0) << serverBuild;
	std::filesystem::path serverExe = project / "Builds" / "Server" / "PackageProbeServer" SLT_TEST_PLAYER_SUFFIX;
	str serverRun = RunCommand("\"" + serverExe.generic_string() + "\" --frames 4", exitCode);
	EXPECT_EQ(exitCode, 0) << serverRun;
	EXPECT_NE(serverRun.find(PACKAGE_MARKER), str::npos) << serverRun;
	EXPECT_NE(serverRun.find("type=registered"), str::npos) << serverRun;
	EXPECT_EQ(serverRun.find("type=MISSING"), str::npos) << serverRun;
}

TEST_F(PlayerBuildIntegrationTest, ProjectWithoutCSharpShipsNoCSharp) {
	constexpr const char* PACKAGE_ID = "dev.shalltear.csharp";
	constexpr const char* PACKAGE_ARCHIVE = "CSharp.a";
	constexpr const char* PACKAGE_OBJECT = "ScriptRuntime.cpp.o";
	const char* const packageSymbol = std::string_view(SLT_TEST_HOST_TARGET) == "MacOS" ? "9Shalltear10CSharpImpl" : "Shalltear::CSharpImpl::";
	const char* const registrySymbol = std::string_view(SLT_TEST_HOST_TARGET) == "MacOS" ? "9Shalltear12TypeRegistry" : "Shalltear::TypeRegistry::";
	constexpr const char* BRIDGED_PACKAGES = "dev.shalltear.animation;dev.shalltear.audio;dev.shalltear.physics3d;dev.shalltear.network;"
											 "dev.shalltear.postprocessing;dev.shalltear.visualeffects;dev.shalltear.terrain";
	constexpr const char* BRIDGED_OBJECTS[] = {"Animator.cpp.o", "AudioSystem.cpp.o", "PhysicsWorld.cpp.o", "Network.cpp.o", "PostProcessing.cpp.o", "VisualEffects.cpp.o", "Terrain.cpp.o", "TerrainCollider.cpp.o"};
	constexpr const char* BRIDGE_OBJECTS[] = {"AnimationBindings.cpp.o", "AudioBindings.cpp.o", "PhysicsBindings.cpp.o",
											  "NetworkCSharpPackage.cpp.o", "PostProcessingCSharpPackage.cpp.o", "VisualEffectsCSharpPackage.cpp.o",
											  "TerrainCSharpPackage.cpp.o", "TerrainPhysics3DCSharpPackage.cpp.o"};

	std::filesystem::path project = _root / "ScriptlessProject";
	std::filesystem::create_directories(project / "Assets");
	{
		Config projectFile;
		projectFile.SetString("Project", "name", "Scriptless");
		ASSERT_TRUE(projectFile.Save(Path(project.generic_string() + "/Project.ini")));
	}
	{
		BuildProfile profile;
		profile.name = "Windows";
		profile.target = SLT_TEST_HOST_TARGET;
		profile.SetList("scenes", Vector<str>{});
		profile.SetString("configuration", _config);
		ASSERT_TRUE(BuildProfileOps::SaveProfile(
			BuildProfileOps::GetProfilePath(project.generic_string(), "Windows"), profile));
	}
	{
		Config settings;
		settings.SetString("Packages", "enabled", BRIDGED_PACKAGES);
		ASSERT_TRUE(settings.Save(Path(project.generic_string() + "/ProjectSettings.ini")));
	}
	const std::filesystem::path staging = project / "Builds" / "Windows";
	const str command = "\"" + EditorExecutable() + "\" --project \"" + project.generic_string() + "\" --build Windows";
	const auto build = [&](const std::filesystem::path& map, int& exitCode) {
		const str previous = TestPlatform::GetEnvironment("LDFLAGS");
		const str mapFlag = std::string_view(SLT_TEST_HOST_TARGET) == "MacOS" ? "-Wl,-map," : "-Wl,-Map=";
		TestPlatform::SetEnvironment("LDFLAGS", mapFlag + map.generic_string());
		str log = RunCommand(command, exitCode);
		TestPlatform::SetEnvironment("LDFLAGS", previous);
		return log;
	};

	int exitCode = 0;
	const std::filesystem::path plainMap = _root / "scriptless.map";
	const str plainLog = build(plainMap, exitCode);
	ASSERT_EQ(exitCode, 0) << plainLog;
	const str plain = ReadAllBytes(plainMap);
	ASSERT_NE(plain.find("TypeRegistry.cpp.o"), str::npos) << plainLog;
	ASSERT_NE(plain.find(registrySymbol), str::npos) << plainLog;
	for (const char* object : BRIDGED_OBJECTS) {
		EXPECT_NE(plain.find(object), str::npos) << object << plainLog;
	}
	for (const char* object : BRIDGE_OBJECTS) {
		EXPECT_EQ(plain.find(object), str::npos) << object;
	}
	EXPECT_EQ(plain.find(PACKAGE_OBJECT), str::npos);
	EXPECT_EQ(plain.find(packageSymbol), str::npos);
	EXPECT_EQ(plain.find("NativeAOTHost"), str::npos);
	std::error_code ec;
	for (const std::filesystem::directory_entry& entry : std::filesystem::recursive_directory_iterator(staging, ec)) {
		EXPECT_EQ(entry.path().filename().generic_string().find("GameScripts"), str::npos) << entry.path().generic_string();
		EXPECT_EQ(entry.path().filename().generic_string().find("DotNet"), str::npos) << entry.path().generic_string();
	}

	if (!std::filesystem::is_regular_file(std::filesystem::path(SDKRoot()) / "lib" / PACKAGE_ARCHIVE, ec)) {
		return;
	}
	{
		Config settings;
		settings.SetString("Packages", "enabled", str(PACKAGE_ID) + ";" + BRIDGED_PACKAGES);
		ASSERT_TRUE(settings.Save(Path(project.generic_string() + "/ProjectSettings.ini")));
	}
	std::filesystem::remove_all(project / "Library" / "Player", ec);
	const std::filesystem::path scriptedMap = _root / "scripted.map";
	const str scriptedLog = build(scriptedMap, exitCode);
	ASSERT_EQ(exitCode, 0) << scriptedLog;
	const str scripted = ReadAllBytes(scriptedMap);
	EXPECT_NE(scripted.find(PACKAGE_OBJECT), str::npos) << scriptedLog;
	EXPECT_NE(scripted.find(packageSymbol), str::npos) << scriptedLog;
	for (const char* object : BRIDGE_OBJECTS) {
		EXPECT_NE(scripted.find(object), str::npos) << object << scriptedLog;
	}
}

TEST_F(PlayerBuildIntegrationTest, DisabledPackageLinkRefused) {
	Config projectFile;
	projectFile.SetString("Project", "name", "PackageCallProbe");
	ASSERT_TRUE(projectFile.Save(Path(Root() + "/Project.ini")));

	ScriptProjectOps::ScaffoldOptions scaffoldOptions;
	scaffoldOptions.moduleName = "PackageCallProbe";
	scaffoldOptions.sdkRoot = SDKRoot();
	ScriptProjectOps::ScaffoldResult scaffolded;
	ASSERT_TRUE(ScriptProjectOps::ScaffoldScriptProject(Root(), scaffoldOptions, scaffolded));
	const str scaffoldedLists = FileSystem::ReadTextFile(Path(Root() + "/CMakeLists.txt"), MemTag::Editor);
	ASSERT_EQ(scaffoldedLists.find("Physics3D"), str::npos) << scaffoldedLists;

	WriteFile("Source/PackageCall.cpp", R"(#include "Shalltear.h"

u32 PackageCallOverlapCount() {
	Vector<Handle<Collider>> results;
	return Physics::OverlapSphere(Vec3{0.0f, 0.0f, 0.0f}, 1.0f, results);
}
)");
	CppToolchain::DiscoveryOptions discovery;
	discovery.sdkRoot = SDKRoot();
	discovery.probeVersions = false;
	const CppToolchain::ToolchainInfo toolchain = CppToolchain::Discover(discovery);
	auto configure = [&](const char* directory, const char* packages, int& outExitCode) {
		return RunCMake("-S \"" + Root() + "\" -B \"" + Root() + "/Library/" + directory + "\" -G Ninja" +
							" -DCMAKE_BUILD_TYPE=" + _config + " -DCMAKE_CXX_COMPILER=\"" + toolchain.compiler.path + "\"" +
							" -DCMAKE_MAKE_PROGRAM=\"" + toolchain.ninja.path + "\" -DShalltear_ROOT=\"" + SDKRoot() + "\"" +
							(toolchain.sdkToolchainFile.empty() ? str() : " -DCMAKE_TOOLCHAIN_FILE=\"" + toolchain.sdkToolchainFile + "\"") +
							" -DSHALLTEAR_PLAYER_TARGET=" SLT_TEST_HOST_TARGET " -DSHALLTEAR_ENABLED_PACKAGES=\"" + packages + "\"",
						outExitCode);
	};
	auto build = [&](const char* directory, int& outExitCode) {
		return RunCMake("--build \"" + Root() + "/Library/" + directory + "\"", outExitCode);
	};

	int exitCode = 0;
	const str configured = configure("PlayerOn", "dev.shalltear.physics3d", exitCode);
	ASSERT_EQ(exitCode, 0) << configured;
	const str built = build("PlayerOn", exitCode);
	EXPECT_EQ(exitCode, 0) << built;

	const str configuredOff = configure("PlayerOff", "", exitCode);
	ASSERT_EQ(exitCode, 0) << configuredOff;
	const str builtOff = build("PlayerOff", exitCode);
	EXPECT_NE(exitCode, 0) << builtOff;
	EXPECT_NE(builtOff.find("undeclared identifier 'Physics'"), str::npos) << builtOff;

	WriteFile("CMakeLists.txt", scaffoldedLists + "\ntarget_link_libraries(PackageCallProbe PRIVATE Shalltear::Audio)\n");
	const str refused = configure("PlayerRefused", "dev.shalltear.physics3d", exitCode);
	EXPECT_NE(exitCode, 0) << refused;
	EXPECT_NE(refused.find("dev.shalltear.audio is not"), str::npos) << refused;
}

TEST_F(PlayerBuildIntegrationTest, PlayerHasNoImportPipeline) {
	constexpr const char* PARSER_MARKER = "sparse accessors aren't supported";
	constexpr const char* PREFAB_MARKER = "has shear (importing its closest TRS)";
	constexpr const char* PRIMITIVE_MARKER = "PrimitiveMeshImporter: '{}' has unknown shape '{}'";
	constexpr const char* UFBX_MARKER = "Kaydara FBX Binary";
	constexpr const char* ASTC_MARKER = "ASTC 4x4 sRGB";
	constexpr const char* PIPELINE_ID = "dev.shalltear.importpipeline";

	std::filesystem::path project = _root / "ToolStripProject";
	std::filesystem::create_directories(project / "Assets");
	{
		Config projectFile;
		projectFile.SetString("Project", "name", "ToolStrip");
		ASSERT_TRUE(projectFile.Save(Path(project.generic_string() + "/Project.ini")));
	}
	{
		BuildProfile profile;
		profile.name = "Windows";
		profile.target = SLT_TEST_HOST_TARGET;
		profile.SetList("scenes", Vector<str>{});
		profile.SetString("configuration", _config);
		ASSERT_TRUE(BuildProfileOps::SaveProfile(
			BuildProfileOps::GetProfilePath(project.generic_string(), "Windows"), profile));
	}

	{
		Config settings;
		settings.SetString("Packages", "enabled", PIPELINE_ID);
		ASSERT_TRUE(settings.Save(Path(project.generic_string() + "/ProjectSettings.ini")));
	}

	int exitCode = 0;
	str buildLog = RunCommand(
		"\"" + EditorExecutable() + "\" --project \"" + project.generic_string() + "\" --build Windows", exitCode);
	ASSERT_EQ(exitCode, 0) << buildLog;

	std::filesystem::path playerExe = StagedPlayerExe(project / "Builds" / "Windows", "ToolStrip");
	ASSERT_TRUE(std::filesystem::exists(playerExe)) << buildLog;

	str bytes = ReadAllBytes(playerExe);
	ASSERT_FALSE(bytes.empty());

	EXPECT_EQ(bytes.find(PARSER_MARKER), str::npos);
	EXPECT_EQ(bytes.find(PREFAB_MARKER), str::npos);
	EXPECT_EQ(bytes.find(PRIMITIVE_MARKER), str::npos);
	EXPECT_EQ(bytes.find(UFBX_MARKER), str::npos);
	EXPECT_EQ(bytes.find(ASTC_MARKER), str::npos);

	for (const char* typeName : {"TextureAsset", "UIDocumentAsset", "StyleSheetAsset", "MeshAsset", "PrefabAsset"}) {
		EXPECT_NE(bytes.find(typeName), str::npos) << typeName;
	}

	str runLog = RunCommand("\"" + playerExe.generic_string() + "\" --frames 4", exitCode);
	EXPECT_EQ(exitCode, 0) << runLog;
	EXPECT_EQ(runLog.find("could not be resolved"), str::npos) << runLog;
}

TEST_F(PlayerBuildIntegrationTest, PlayerHasNoBuildMachinePath) {
	{
		Config projectFile;
		projectFile.SetString("Project", "name", "PathStrip");
		ASSERT_TRUE(projectFile.Save(Path(Root() + "/Project.ini")));
	}
	ScriptProjectOps::ScaffoldOptions scaffoldOptions;
	scaffoldOptions.moduleName = "PathStrip";
	scaffoldOptions.sdkRoot = SDKRoot();
	scaffoldOptions.editorExecutable = ScriptProjectOps::GetEditorExecutablePath();
	ScriptProjectOps::ScaffoldResult scaffolded;
	ASSERT_TRUE(ScriptProjectOps::ScaffoldScriptProject(Root(), scaffoldOptions, scaffolded));
	WriteProfile("Windows", SLT_TEST_HOST_TARGET, {});

	CompileService service;
	service.RefreshToolchain();
	ASSERT_TRUE(RunCompile(service));

	int exitCode = 0;
	str buildLog = RunCommand("\"" + EditorExecutable() + "\" --project \"" + Root() + "\" --build Windows", exitCode);
	ASSERT_EQ(exitCode, 0) << buildLog;
	std::filesystem::path playerExe = StagedPlayerExe(_root / "Builds" / "Windows", "PathStrip");
	ASSERT_TRUE(std::filesystem::exists(playerExe)) << buildLog;

	str binary = ReadAllBytes(playerExe);
	TestPlatform::BlankUnloadedSections(binary);
	const str bytes = StringUtil::ToLower(binary);
	ASSERT_FALSE(bytes.empty());

	const str checkout = EngineAssets().parent_path().generic_string();
	ASSERT_FALSE(checkout.empty());
	for (const str& root : {checkout, Root()}) {
		const str forward = StringUtil::ToLower(root);
		EXPECT_EQ(bytes.find(forward), str::npos) << root;
		EXPECT_EQ(bytes.find(StringUtil::Replace(forward, "/", "\\")), str::npos) << root;
	}

	for (const char* mapped : {"source/examplecomponent.cpp", "source/core/private/"}) {
		const str forward = mapped;
		EXPECT_TRUE(bytes.find(forward) != str::npos || bytes.find(StringUtil::Replace(forward, "/", "\\")) != str::npos)
			<< mapped;
	}
}

TEST_F(PlayerBuildIntegrationTest, PlayerLinksNoneOfCoresImportTier) {
	constexpr const char* SHADER_IMPORT_MARKER = "ShaderAsset: source '{}' is empty/unreadable";
	constexpr const char* TEXTURE_IMPORT_MARKER = "TextureAsset: '{}' unreadable";
	constexpr const char* COMPILER_MARKER = "dxcompiler.dll";
	constexpr const char* REFLECTION_MARKER = "not a SPIR-V module (bad magic)";
	constexpr const char* DECODER_MARKER = "bad DQT type";
	constexpr const char* FORWARDER_MARKER = "(no ImportTier::Install in this process)";

	std::filesystem::path project = _root / "TierStripProject";
	std::filesystem::create_directories(project / "Assets");
	{
		Config projectFile;
		projectFile.SetString("Project", "name", "TierStrip");
		ASSERT_TRUE(projectFile.Save(Path(project.generic_string() + "/Project.ini")));
	}
	{
		BuildProfile profile;
		profile.name = "Windows";
		profile.target = SLT_TEST_HOST_TARGET;
		profile.SetList("scenes", Vector<str>{});
		profile.SetString("configuration", _config);
		ASSERT_TRUE(BuildProfileOps::SaveProfile(
			BuildProfileOps::GetProfilePath(project.generic_string(), "Windows"), profile));
	}

	int exitCode = 0;
	str buildLog = RunCommand(
		"\"" + EditorExecutable() + "\" --project \"" + project.generic_string() + "\" --build Windows", exitCode);
	ASSERT_EQ(exitCode, 0) << buildLog;

	std::filesystem::path playerExe = StagedPlayerExe(project / "Builds" / "Windows", "TierStrip");
	ASSERT_TRUE(std::filesystem::exists(playerExe)) << buildLog;
	str bytes = ReadAllBytes(playerExe);
	ASSERT_FALSE(bytes.empty());

	EXPECT_EQ(bytes.find(SHADER_IMPORT_MARKER), str::npos);
	EXPECT_EQ(bytes.find(TEXTURE_IMPORT_MARKER), str::npos);
	EXPECT_EQ(bytes.find(COMPILER_MARKER), str::npos);
	EXPECT_EQ(bytes.find(REFLECTION_MARKER), str::npos);
	EXPECT_EQ(bytes.find(DECODER_MARKER), str::npos);
	EXPECT_NE(bytes.find(FORWARDER_MARKER), str::npos);

	str runLog = RunCommand("\"" + playerExe.generic_string() + "\" --frames 4", exitCode);
	EXPECT_EQ(exitCode, 0) << runLog;
}

TEST_F(PlayerBuildIntegrationTest, PlayerHasNoGraphCode) {
	constexpr const char* COMPILER_MARKER = "has more inputs than the compiler supports";
	constexpr const char* IMPORTER_MARKER = "is a node shader file in a format this engine doesn't import";
	constexpr const char* GENERATOR_MARKER = "ShalltearGraphWorldToTangent";
	constexpr const char* LIBRARY_MARKER = "Sample Texture 2D LOD";

	{
		Config projectFile;
		projectFile.SetString("Project", "name", "GraphStrip");
		ASSERT_TRUE(projectFile.Save(Path(Root() + "/Project.ini")));
	}
	WriteFile("Assets/Tint.slshader",
			  "{\"_type\":\"NodeShader\",\"version\":1,\"nextId\":5,\"settings\":{\"target\":\"unlit\"},"
			  "\"properties\":[{\"id\":1,\"name\":\"Tint\",\"reference\":\"tint\",\"type\":\"Color\",\"default\":[1,1,1,1]}],"
			  "\"nodes\":[{\"id\":2,\"def\":\"Input/Property\",\"x\":0,\"y\":0,\"settings\":{\"property\":1}}],"
			  "\"contexts\":[{\"id\":3,\"def\":\"Context/Fragment\",\"x\":300,\"y\":0,\"blocks\":["
			  "{\"id\":4,\"def\":\"Block/BaseColor\",\"in\":{\"Value\":{\"from\":[2,\"Out\"]}}}]}],"
			  "\"groups\":[],\"notes\":[]}\n");
	AssetDatabase::ScanProjectDirectory();
	const Guid graph = AssetDatabase::LookupGuid(Path("project://Assets/Tint.slshader"));
	ASSERT_TRUE(graph.IsValid());
	WriteFile("Assets/Tint.mat", "{\n\t\"shader\": \"" + graph.ToString() + "\",\n\t\"colors\": { \"tint\": [0.2, 0.6, 0.4, 1] }\n}\n");
	AssetDatabase::ScanProjectDirectory();
	auto* material = static_cast<MaterialAsset*>(AssetDatabase::LoadAsset(Path("project://Assets/Tint.mat")));
	ASSERT_NE(material, nullptr);
	ASSERT_TRUE(material->shader.IsValid());

	Handle<Scene> scene = SceneSystem::CreateScene("Graph");
	Handle<SceneObject> quad = SceneSystem::CreateObject("Quad", scene);
	Handle<MeshRenderer> renderer = quad->AddComponent<MeshRenderer>();
	renderer->SetMesh(Handle<MeshAsset>(static_cast<MeshAsset*>(AssetDatabase::LoadAsset(Path(GetPrimitiveMeshPath(PrimitiveShape::Quad))))));
	renderer->SetMaterial(0, Handle<MaterialAsset>(material));
	Handle<SceneObject> camera = SceneSystem::CreateObject("Camera", scene);
	camera->SetLocalPosition(Vec3(0.0f, 0.0f, 3.0f));
	camera->AddComponent<Camera>();
	std::filesystem::create_directories(_root / "Assets" / "Scenes");
	ASSERT_TRUE(SceneSystem::SaveScene(scene, Path("project://Assets/Scenes/Graph.scene")));
	SceneSystem::UnloadScene(scene);
	SceneSystem::EndFrame();
	AssetDatabase::ScanProjectDirectory();
	WriteProfile("Windows", SLT_TEST_HOST_TARGET, {"Assets/Scenes/Graph.scene"});

	int exitCode = 0;
	str buildLog = RunCommand("\"" + EditorExecutable() + "\" --project \"" + Root() + "\" --build Windows", exitCode);
	ASSERT_EQ(exitCode, 0) << buildLog;
	std::filesystem::path playerExe = StagedPlayerExe(_root / "Builds" / "Windows", "GraphStrip");
	ASSERT_TRUE(std::filesystem::exists(playerExe)) << buildLog;

	{
		PakReader shipped;
		str packageError;
		ASSERT_TRUE(shipped.Mount(Path(StagedContentPak(_root / "Builds" / "Windows", "GraphStrip").generic_string()), packageError))
			<< packageError;
		u32 index = shipped.FindAsset(graph);
		ASSERT_NE(index, PAK_INVALID_INDEX) << buildLog;
		const PakAssetEntry* entry = shipped.GetAsset(index);
		ASSERT_NE(entry, nullptr);
		Buffer payloadBytes;
		ASSERT_TRUE(shipped.ReadRegion(entry->regionIndex, payloadBytes, packageError)) << packageError;
		CookReader descriptor = shipped.GetDescriptor(index);
		CookReader payload(payloadBytes.data, payloadBytes.size);
		ShaderAsset cooked;
		ASSERT_TRUE(cooked.LoadCooked(descriptor, payload));
		ASSERT_FALSE(cooked.variants.empty());
		EXPECT_FALSE(cooked.variants[SHADER_BASE_VARIANT].pixelCode.empty());
	}

	str bytes = ReadAllBytes(playerExe);
	ASSERT_FALSE(bytes.empty());
	EXPECT_EQ(bytes.find(COMPILER_MARKER), str::npos);
	EXPECT_EQ(bytes.find(IMPORTER_MARKER), str::npos);
	EXPECT_EQ(bytes.find(GENERATOR_MARKER), str::npos);
	EXPECT_EQ(bytes.find(LIBRARY_MARKER), str::npos);
	for (const char* typeName : {"ShaderAsset", "MaterialAsset", "MeshRenderer"}) {
		EXPECT_NE(bytes.find(typeName), str::npos) << typeName;
	}

	str runLog = RunCommand("\"" + playerExe.generic_string() + "\" --frames 4", exitCode);
	EXPECT_EQ(exitCode, 0) << runLog;
	EXPECT_EQ(runLog.find("could not be resolved"), str::npos) << runLog;
}

TEST_F(PlayerBuildIntegrationTest, PlayerHasNoOpusEncoder) {
	constexpr u8 ENCODER_MARKER[] = {0xE2, 0xF7, 0x02, 0xF4, 0x05, 0xFF, 0x08, 0x09, 0x09, 0x08, 0xF3, 0x12, 0xEF, 0xDE, 0xFB, 0x11};
	constexpr u8 DECODER_MARKER[] = {0x08, 0x00, 0x0A, 0x00, 0x0C, 0x00, 0x0E, 0x00, 0x10, 0x00, 0x14, 0x00, 0x18, 0x00, 0x1C,
									 0x00, 0x22, 0x00, 0x28, 0x00, 0x30, 0x00, 0x3C, 0x00, 0x4E, 0x00, 0x64, 0x00};
	const std::string_view encoder(reinterpret_cast<const char*>(ENCODER_MARKER), sizeof(ENCODER_MARKER));
	const std::string_view decoder(reinterpret_cast<const char*>(DECODER_MARKER), sizeof(DECODER_MARKER));

	str archive;
	for (const char* directory : {"lib", "Lib"}) {
		const std::filesystem::path candidate = std::filesystem::path(SDKRoot()) / directory / "Audio.a";
		if (std::filesystem::exists(candidate)) {
			archive = ReadAllBytes(candidate);
			break;
		}
	}
	ASSERT_FALSE(archive.empty()) << SDKRoot();
	ASSERT_NE(archive.find(encoder), str::npos);
	ASSERT_NE(archive.find(decoder), str::npos);

	std::filesystem::path project = _root / "OpusProject";
	std::filesystem::create_directories(project / "Assets");
	{
		Config projectFile;
		projectFile.SetString("Project", "name", "OpusProbe");
		ASSERT_TRUE(projectFile.Save(Path(project.generic_string() + "/Project.ini")));
	}
	{
		BuildProfile profile;
		profile.name = "Windows";
		profile.target = SLT_TEST_HOST_TARGET;
		profile.SetList("scenes", Vector<str>{});
		profile.SetString("configuration", _config);
		ASSERT_TRUE(BuildProfileOps::SaveProfile(BuildProfileOps::GetProfilePath(project.generic_string(), "Windows"), profile));
	}
	{
		Config settings;
		settings.SetString("Packages", "enabled", "dev.shalltear.audio");
		settings.SetString("Audio", "device", "None");
		ASSERT_TRUE(settings.Save(Path(project.generic_string() + "/ProjectSettings.ini")));
	}

	int exitCode = 0;
	str buildLog = RunCommand("\"" + EditorExecutable() + "\" --project \"" + project.generic_string() + "\" --build Windows", exitCode);
	ASSERT_EQ(exitCode, 0) << buildLog;
	std::filesystem::path playerExe = StagedPlayerExe(project / "Builds" / "Windows", "OpusProbe");
	ASSERT_TRUE(std::filesystem::exists(playerExe)) << buildLog;

	str bytes = ReadAllBytes(playerExe);
	ASSERT_FALSE(bytes.empty());
	EXPECT_NE(bytes.find(decoder), str::npos);
	EXPECT_EQ(bytes.find(encoder), str::npos);

	str runLog = RunCommand("\"" + playerExe.generic_string() + "\" --frames 4", exitCode);
	EXPECT_EQ(exitCode, 0) << runLog;
}

TEST_F(PlayerBuildIntegrationTest, BuildRefusesSDKFromDifferentEngineBuild) {
	Config projectFile;
	projectFile.SetString("Project", "name", "StaleSDKPlayer");

	std::filesystem::path stalePackage = _root / "StaleSDK";
	if (!StaleSDK::Fabricate(SDKRoot(), stalePackage, "0bad0bad0bad")) {
		GTEST_SKIP();
	}
	ASSERT_TRUE(projectFile.Save(Path(Root() + "/Project.ini")));

	ScopedSettingsStore settings(_root / "SettingsStore",
								 "[Editor/Build]\nstaticSDKRoot = " + stalePackage.generic_string() + "\n");

	std::error_code ec;
	std::filesystem::create_directories(_root / "Assets" / "Scenes", ec);
	Handle<Scene> scene = SceneSystem::CreateScene("Stale");
	SceneSystem::CreateObject("Camera", scene).Get()->AddComponent<Camera>();
	ASSERT_TRUE(SceneSystem::SaveScene(scene, Path("project://Assets/Scenes/Stale.scene")));
	SceneSystem::UnloadScene(scene);
	SceneSystem::EndFrame();
	AssetDatabase::ScanProjectDirectory();

	WriteProfile("Windows", SLT_TEST_HOST_TARGET, {"Assets/Scenes/Stale.scene"});

	BuildResult result = Build({"Windows"});
	ASSERT_EQ(result.profiles.size(), 1u);

	EXPECT_EQ(result.profiles[0].outcome, BuildOutcome::Failed) << DescribeFailure(result);

	bool refusedAtConfigure = false;
	for (const BuildIssue& issue : result.profiles[0].issues) {
		refusedAtConfigure = refusedAtConfigure || issue.message.find("configure failed") != str::npos;
	}
	EXPECT_TRUE(refusedAtConfigure) << DescribeFailure(result);

	EXPECT_FALSE(std::filesystem::exists(StagedPlayerExe(_root / "Builds" / "Windows", "StaleSDKPlayer")));
}

TEST_F(PlayerBuildIntegrationTest, SwitchedSDKReachesTheNextBuild) {
	Config projectFile;
	projectFile.SetString("Project", "name", "SwitchedSDKPlayer");

	std::filesystem::path stalePackage = _root / "StaleSDK";
	if (!StaleSDK::Fabricate(SDKRoot(), stalePackage, "0bad0bad0bad")) {
		GTEST_SKIP();
	}
	ASSERT_TRUE(projectFile.Save(Path(Root() + "/Project.ini")));

	std::error_code ec;
	std::filesystem::create_directories(_root / "Assets" / "Scenes", ec);
	Handle<Scene> scene = SceneSystem::CreateScene("Switched");
	SceneSystem::CreateObject("Camera", scene).Get()->AddComponent<Camera>();
	ASSERT_TRUE(SceneSystem::SaveScene(scene, Path("project://Assets/Scenes/Switched.scene")));
	SceneSystem::UnloadScene(scene);
	SceneSystem::EndFrame();
	AssetDatabase::ScanProjectDirectory();

	WriteProfile("Windows", SLT_TEST_HOST_TARGET, {"Assets/Scenes/Switched.scene"});

	{
		ScopedSettingsStore settings(_root / "FirstSettings", "[Editor/Build]\nstaticSDKRoot = " + SDKRoot() + "\n");
		BuildResult first = Build({"Windows"});
		ASSERT_EQ(first.profiles.size(), 1u);
		ASSERT_EQ(first.profiles[0].outcome, BuildOutcome::Succeeded) << DescribeFailure(first);
	}

	ScopedSettingsStore settings(_root / "SecondSettings", "[Editor/Build]\nstaticSDKRoot = " + stalePackage.generic_string() + "\n");
	BuildResult second = Build({"Windows"});
	ASSERT_EQ(second.profiles.size(), 1u);
	EXPECT_EQ(second.profiles[0].outcome, BuildOutcome::Failed) << DescribeFailure(second);
	bool refusedAtConfigure = false;
	for (const BuildIssue& issue : second.profiles[0].issues) {
		refusedAtConfigure = refusedAtConfigure || issue.message.find("configure failed") != str::npos;
	}
	EXPECT_TRUE(refusedAtConfigure) << DescribeFailure(second);
}

TEST_F(PlayerBuildIntegrationTest, BatchCompileLetsAFreshProjectBuild) {
	{
		Config projectFile;
		projectFile.SetString("Project", "name", "BatchCompiled");
		ASSERT_TRUE(projectFile.Save(Path(Root() + "/Project.ini")));
	}
	ScriptProjectOps::ScaffoldOptions scaffoldOptions;
	scaffoldOptions.moduleName = "BatchCompiled";
	scaffoldOptions.sdkRoot = SDKRoot();
	scaffoldOptions.editorExecutable = ScriptProjectOps::GetEditorExecutablePath();
	ScriptProjectOps::ScaffoldResult scaffolded;
	ASSERT_TRUE(ScriptProjectOps::ScaffoldScriptProject(Root(), scaffoldOptions, scaffolded));
	WriteProfile("Windows", SLT_TEST_HOST_TARGET, {});
	const str editor = "\"" + EditorExecutable() + "\" --project \"" + Root() + "\"";

	int exitCode = 0;
	const str refused = RunCommand(editor + " --build Windows", exitCode);
	EXPECT_EQ(exitCode, 2) << refused;
	EXPECT_NE(refused.find("add --compile"), str::npos) << refused;

	const str compiled = RunCommand(editor + " --compile", exitCode);
	ASSERT_EQ(exitCode, 0) << compiled;
	EXPECT_EQ(compiled.find("nothing to build"), str::npos) << compiled;
	EXPECT_TRUE(std::filesystem::exists(ScriptProjectOps::GetModuleBinaryPath(Root(), _config))) << compiled;

	{
		std::ofstream source(_root / "Source" / "ExampleComponent.cpp", std::ios::binary | std::ios::app);
		source << "\nstatic_assert(sizeof(int) >= 2);\n";
	}
	const str stale = RunCommand(editor + " --build Windows", exitCode);
	EXPECT_EQ(exitCode, 2) << stale;
	EXPECT_NE(stale.find("is out of date"), str::npos) << stale;

	const str built = RunCommand(editor + " --compile --build Windows", exitCode);
	ASSERT_EQ(exitCode, 0) << built;
	EXPECT_TRUE(std::filesystem::exists(StagedPlayerExe(_root / "Builds" / "Windows", "BatchCompiled"))) << built;
}

TEST_F(PlayerBuildIntegrationTest, BatchIndexLetsAnUnopenedProjectBuild) {
	{
		Config projectFile;
		projectFile.SetString("Project", "name", "Unopened");
		ASSERT_TRUE(projectFile.Save(Path(Root() + "/Project.ini")));
	}
	std::error_code ec;
	std::filesystem::create_directories(_root / "Assets" / "Scenes", ec);
	Handle<Scene> scene = SceneSystem::CreateScene("Unopened");
	SceneSystem::CreateObject("Camera", scene).Get()->AddComponent<Camera>();
	ASSERT_TRUE(SceneSystem::SaveScene(scene, Path("project://Assets/Scenes/Unopened.scene")));
	SceneSystem::UnloadScene(scene);
	SceneSystem::EndFrame();
	std::filesystem::remove(_root / ".assets.db", ec);
	WriteProfile("Windows", SLT_TEST_HOST_TARGET, {"Assets/Scenes/Unopened.scene"});
	const str editor = "\"" + EditorExecutable() + "\" --project \"" + Root() + "\"";

	int exitCode = 0;
	const str refused = RunCommand(editor + " --build Windows", exitCode);
	EXPECT_NE(exitCode, 0) << refused;
	EXPECT_NE(refused.find("add --index"), str::npos) << refused;

	const str built = RunCommand(editor + " --index --build Windows", exitCode);
	ASSERT_EQ(exitCode, 0) << built;
	EXPECT_TRUE(std::filesystem::exists(_root / ".assets.db"));
	EXPECT_TRUE(std::filesystem::exists(StagedPlayerExe(_root / "Builds" / "Windows", "Unopened"))) << built;
}

TEST_F(PlayerBuildIntegrationTest, PlayerCarriesLoadableCoreTypes) {
	constexpr const char* ALWAYS_PRESENT_CONTROL = "Object";

	std::filesystem::path project = _root / "AnchorProject";
	std::filesystem::create_directories(project / "Assets");
	{
		Config projectFile;
		projectFile.SetString("Project", "name", "AnchorProbe");
		ASSERT_TRUE(projectFile.Save(Path(project.generic_string() + "/Project.ini")));
	}
	{
		BuildProfile profile;
		profile.name = "Windows";
		profile.target = SLT_TEST_HOST_TARGET;
		profile.SetList("scenes", Vector<str>{});
		profile.SetString("configuration", _config);
		ASSERT_TRUE(BuildProfileOps::SaveProfile(
			BuildProfileOps::GetProfilePath(project.generic_string(), "Windows"), profile));
	}

	int exitCode = 0;
	str build = RunCommand(
		"\"" + EditorExecutable() + "\" --project \"" + project.generic_string() + "\" --build Windows", exitCode);
	ASSERT_EQ(exitCode, 0) << build;

	std::filesystem::path playerExe = StagedPlayerExe(project / "Builds" / "Windows", "AnchorProbe");
	ASSERT_TRUE(std::filesystem::exists(playerExe)) << build;
	str bytes = ReadAllBytes(playerExe);
	ASSERT_FALSE(bytes.empty());

	const auto carries = [&bytes](const char* name) {
		str needle;
		needle.push_back('\0');
		needle += name;
		needle.push_back('\0');
		return bytes.find(needle) != str::npos;
	};

	ASSERT_TRUE(carries(ALWAYS_PRESENT_CONTROL));

#define SLT_EXPECT_CARRIED(TypeName)                                                                              \
	EXPECT_TRUE(carries(#TypeName))                                                                               \
		<< "the player dropped " #TypeName ". Every cooked row naming it loads as an unloaded type. Its owner's " \
		   "list in StaticLinkAnchors.h names it (the owning system's Initialize is no longer in the link)";
	SLT_SCENE_SYSTEM_ANCHORS(SLT_EXPECT_CARRIED)
	SLT_ASSET_DATABASE_ANCHORS(SLT_EXPECT_CARRIED)
	SLT_RENDER_SYSTEM_ANCHORS(SLT_EXPECT_CARRIED)
	SLT_UI_SYSTEM_ANCHORS(SLT_EXPECT_CARRIED)
#undef SLT_EXPECT_CARRIED

	str run = RunCommand("\"" + playerExe.generic_string() + "\" --frames 4", exitCode);
	EXPECT_EQ(exitCode, 0) << run;
	EXPECT_EQ(run.find("unloaded type"), str::npos) << run;
}

TEST_F(PlayerBuildIntegrationTest, BuiltGameShowsIcon) {
	constexpr u8 COLOR[4] = {200, 40, 90, 255};

	std::filesystem::path project = _root / "IconProject";
	std::filesystem::create_directories(project / "Assets");
	{
		Config projectFile;
		projectFile.SetString("Project", "name", "IconProbe");
		ASSERT_TRUE(projectFile.Save(Path(project.generic_string() + "/Project.ini")));
	}
	WriteSolidTGA(project / "Assets" / "Icon.tga", 256, COLOR);
	for (const char* name : {"Iconic", "Plain"}) {
		BuildProfile profile;
		profile.name = name;
		profile.target = SLT_TEST_HOST_TARGET;
		profile.SetList("scenes", Vector<str>{});
		profile.SetString("configuration", _config);
		if (std::string_view(name) == "Iconic") {
			profile.SetString("icon", "Assets/Icon.tga");
		}
		ASSERT_TRUE(BuildProfileOps::SaveProfile(BuildProfileOps::GetProfilePath(project.generic_string(), name), profile));
	}

	int exitCode = 0;
	str buildLog = RunCommand("\"" + EditorExecutable() + "\" --project \"" + project.generic_string() +
								  "\" --build Iconic --build Plain",
							  exitCode);
	ASSERT_EQ(exitCode, 0) << buildLog;
	const std::filesystem::path playerExe = StagedPlayerExe(project / "Builds" / "Iconic", "IconProbe");
	const std::filesystem::path plainExe = StagedPlayerExe(project / "Builds" / "Plain", "IconProbe");
	ASSERT_TRUE(std::filesystem::exists(playerExe)) << buildLog;
	ASSERT_TRUE(std::filesystem::exists(plainExe)) << buildLog;

	const auto isColor = [&COLOR](const TestPlatform::IconImage& image) {
		for (size_t i = 0; i < image.rgba.size(); i += 4) {
			if (std::memcmp(image.rgba.data() + i, COLOR, 4) != 0) {
				return false;
			}
		}
		return !image.rgba.empty();
	};

	const std::vector<TestPlatform::IconImage> fileIcon = TestPlatform::ReadExecutableIcon(playerExe.generic_string());
	EXPECT_TRUE(TestPlatform::ReadExecutableIcon(plainExe.generic_string()).empty());
	if (TestPlatform::ExecutablesCarryIcons()) {
		ASSERT_FALSE(fileIcon.empty());
		EXPECT_EQ(fileIcon.front().size, Vec2I(16, 16));
		EXPECT_EQ(fileIcon.back().size, Vec2I(256, 256));
		for (const TestPlatform::IconImage& image : fileIcon) {
			EXPECT_TRUE(isColor(image)) << image.size.x;
		}
	} else {
		EXPECT_TRUE(fileIcon.empty());
	}

	for (const char* name : {"Iconic", "Plain"}) {
		PakReader package;
		str error;
		ASSERT_TRUE(package.Mount(Path(StagedContentPak(project / "Builds" / name, "IconProbe").generic_string()), error))
			<< error;
		const bool packaged = !package.GetDocument(PakDocumentKind::Icon).empty();
		EXPECT_EQ(packaged, std::string_view(name) == "Iconic" && !TestPlatform::ExecutablesCarryIcons()) << name;
		if (std::string_view(SLT_TEST_HOST_TARGET) == "MacOS") {
			const std::filesystem::path icns = project / "Builds" / name / "IconProbe.app" / "Contents" / "Resources" / "AppIcon.icns";
			EXPECT_EQ(std::filesystem::is_regular_file(icns), std::string_view(name) == "Iconic") << name;
		}
	}

	if (str reason; !CreatesDevice(reason)) {
		GTEST_SKIP() << "no Vulkan device (" << reason << ")";
	}
	struct Game {
		TestPlatform::LaunchedProcess* process = nullptr;
		~Game() { TestPlatform::Terminate(process); }
	} game;
	game.process = TestPlatform::Launch("\"" + playerExe.generic_string() +
										"\" --screen-fullscreen 0 --screen-width 160 --screen-height 120");
	ASSERT_NE(game.process, nullptr);
	str windowsSeen;
	if (!TestPlatform::WaitForWindow(game.process, "IconProbe", 30000, windowsSeen)) {
		GTEST_SKIP() << (windowsSeen.empty() ? str("\n    <none>") : windowsSeen);
	}

	const auto matchesPackaged = [&isColor](const std::vector<TestPlatform::IconImage>& images) {
		if (images.empty()) {
			return false;
		}
		for (const TestPlatform::IconImage& image : images) {
			if (!isColor(image)) {
				return false;
			}
		}
		return true;
	};
	// X11 WMs (e.g. Openbox) can seed a fallback _NET_WM_ICON on map before ApplyPackagedIcon replaces it
	std::vector<TestPlatform::IconImage> windowIcon;
	for (int attempt = 0; attempt < 50; ++attempt) {
		windowIcon = TestPlatform::ReadWindowIcon(game.process);
		if (matchesPackaged(windowIcon)) {
			break;
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(100));
	}
	ASSERT_FALSE(windowIcon.empty());
	for (const TestPlatform::IconImage& image : windowIcon) {
		EXPECT_TRUE(isColor(image)) << image.size.x;
	}

	ASSERT_TRUE(TestPlatform::CloseWindow(game.process));
	i32 gameExitCode = 1;
	ASSERT_TRUE(TestPlatform::WaitForExit(game.process, 60000, gameExitCode));
	EXPECT_EQ(gameExitCode, 0);
}

TEST_F(PlayerBuildIntegrationTest, ProjectOutsideAsciiBuildsAndRuns) {
	const std::filesystem::path project = _root / u8"Projét Олег 太郎";
	std::filesystem::create_directories(project / "Assets");
	{
		Config projectFile;
		projectFile.SetString("Project", "name", "NamesProbe");
		ASSERT_TRUE(projectFile.Save(Path(project.generic_string() + "/Project.ini")));
	}
	BuildProfile profile;
	profile.name = "Plain";
	profile.target = SLT_TEST_HOST_TARGET;
	profile.SetList("scenes", Vector<str>{});
	profile.SetString("configuration", _config);
	ASSERT_TRUE(BuildProfileOps::SaveProfile(BuildProfileOps::GetProfilePath(project.generic_string(), "Plain"), profile));

	const ScopedUserDataDirectory userData(_root / u8"appdata é Олег 太郎");
	int exitCode = 0;
	const str buildLog = RunCommand("\"" + EditorExecutable() + "\" --project \"" + project.generic_string() + "\" --build Plain",
									exitCode);
	ASSERT_EQ(exitCode, 0) << buildLog;
	const std::filesystem::path playerExe = StagedPlayerExe(project / "Builds" / "Plain", "NamesProbe");
	ASSERT_TRUE(std::filesystem::exists(playerExe)) << buildLog;

	const str run = RunCommand("\"" + playerExe.generic_string() +
								   "\" --frames 4 --screen-fullscreen 0 --screen-width 160 --screen-height 120",
							   exitCode);
	EXPECT_EQ(exitCode, 0) << run;
	EXPECT_NE(run.find("NamesProbe"), str::npos) << run;
}

TEST_F(PlayerBuildIntegrationTest, AndroidPackageHasItsEntries) {
	const auto& build = BuildAndroidPlayer();
	if (!build.skip.empty()) {
		GTEST_SKIP() << build.skip;
	}
	ASSERT_EQ(build.exitCode, 0) << build.log;
	ASSERT_TRUE(std::filesystem::is_regular_file(build.package)) << build.log;
	Vector<ZipEntryInfo> entries{GetMemoryResource(MemTag::Debug)};
	str error;
	ASSERT_TRUE(ReadZipDirectory(build.package.generic_string(), entries, error)) << error;
	auto has = [&entries](std::string_view name) {
		return std::any_of(entries.begin(), entries.end(), [name](const ZipEntryInfo& entry) { return entry.name == name; });
	};
	for (const char* name : {"AndroidManifest.xml", "classes.dex", "resources.arsc", "lib/x86_64/libShalltearPlayer.so", "assets/Data/Content.slpak",
							 "assets/THIRD-PARTY-NOTICES.txt"}) {
		EXPECT_TRUE(has(name)) << name;
	}
	for (const ZipEntryInfo& entry : entries) {
		EXPECT_EQ(entry.method, 0) << entry.name;
		if (entry.name.ends_with(".so")) {
			EXPECT_EQ(entry.dataOffset % 16384, 0u) << entry.name;
		}
	}
	Vector<str> problems{GetMemoryResource(MemTag::Debug)};
	AndroidSteps::VerifyPackage(build.package.generic_string(), "x86_64", problems);
	for (const str& problem : problems) {
		ADD_FAILURE() << problem;
	}
	EXPECT_NE(build.log.find("verified (version code 4 of com.shalltear.pocketprobe)"), str::npos) << build.log;
}

TEST_F(PlayerBuildIntegrationTest, AndroidPackageHasItsNotices) {
	const auto& build = BuildAndroidPlayer();
	if (!build.skip.empty()) {
		GTEST_SKIP() << build.skip;
	}
	ASSERT_EQ(build.exitCode, 0) << build.log;
	Vector<ZipEntryInfo> entries{GetMemoryResource(MemTag::Debug)};
	str error;
	ASSERT_TRUE(ReadZipDirectory(build.package.generic_string(), entries, error)) << error;
	const auto notices = std::find_if(entries.begin(), entries.end(), [](const ZipEntryInfo& entry) { return entry.name == "assets/THIRD-PARTY-NOTICES.txt"; });
	ASSERT_NE(notices, entries.end());
	ASSERT_EQ(notices->method, 0);
	const str package = ReadAllBytes(build.package);
	ASSERT_GE(package.size(), notices->dataOffset + notices->size);
	const str text = package.substr(notices->dataOffset, notices->size);
	EXPECT_NE(text.find("a game built with Shalltear for Android"), str::npos);
	for (const char* component : {"libc++ and libc++abi (LLVM, for Android)", "compiler-rt builtins (LLVM, for Android)", "bionic (Android's C library)",
								  "crtbegin_so.o", "FreeType"}) {
		EXPECT_NE(text.find(component), str::npos) << component;
	}
	for (const char* desktopOnly : {"mingw-w64", "libc++.dll"}) {
		EXPECT_EQ(text.find(desktopOnly), str::npos) << desktopOnly;
	}
}

TEST_F(PlayerBuildIntegrationTest, AndroidPackageHasNoFetchedFile) {
	const auto& build = BuildAndroidPlayer();
	if (!build.skip.empty()) {
		GTEST_SKIP() << build.skip;
	}
	ASSERT_EQ(build.exitCode, 0) << build.log;
	Vector<ZipEntryInfo> entries{GetMemoryResource(MemTag::Debug)};
	str error;
	ASSERT_TRUE(ReadZipDirectory(build.package.generic_string(), entries, error)) << error;
	ASSERT_FALSE(entries.empty());
	for (const ZipEntryInfo& entry : entries) {
		const std::string_view name = entry.name;
		const bool dex = name.starts_with("classes") && name.ends_with(".dex") && name.find('/') == std::string_view::npos;
		const bool ours = name == "AndroidManifest.xml" || name == "resources.arsc" || name.starts_with("res/") || name == "lib/x86_64/libShalltearPlayer.so" ||
						  name == "assets/Data/Content.slpak" || name == "assets/THIRD-PARTY-NOTICES.txt";
		EXPECT_TRUE(dex || ours) << name;
	}
}

TEST_F(PlayerBuildIntegrationTest, AndroidManifestPrintsTheMinimumAPI) {
	const auto& build = BuildAndroidPlayer();
	if (!build.skip.empty()) {
		GTEST_SKIP() << build.skip;
	}
	ASSERT_EQ(build.exitCode, 0) << build.log;
	const AndroidTools tools = AndroidTools::Locate();
	int exitCode = -1;
	const str badging = RunCommand("\"" + tools.aapt2 + "\" dump badging \"" + build.package.generic_string() + "\"", exitCode);
	ASSERT_EQ(exitCode, 0) << badging;
	EXPECT_NE(badging.find("package: name='com.shalltear.pocketprobe' versionCode='4'"), str::npos) << badging;
	EXPECT_NE(badging.find(std::format("minSdkVersion:'{}'", tools.minAPI)), str::npos) << badging;
	EXPECT_NE(badging.find(std::format("targetSdkVersion:'{}'", tools.targetAPI)), str::npos) << badging;
	EXPECT_NE(badging.find("uses-feature: name='android.hardware.vulkan.version' version='4206592'"), str::npos) << badging;
	EXPECT_NE(badging.find("launchable-activity: name='dev.shalltear.player.PlayerActivity'"), str::npos) << badging;
}

TEST_F(PlayerBuildIntegrationTest, AndroidBundleHasItsModules) {
	const auto& build = BuildAndroidBundle();
	if (!build.skip.empty()) {
		GTEST_SKIP() << build.skip;
	}
	ASSERT_EQ(build.exitCode, 0) << build.log;
	ASSERT_TRUE(std::filesystem::is_regular_file(build.package)) << build.log;
	Vector<ZipEntryInfo> entries{GetMemoryResource(MemTag::Debug)};
	str error;
	ASSERT_TRUE(ReadZipDirectory(build.package.generic_string(), entries, error)) << error;
	auto has = [&entries](std::string_view name) {
		return std::any_of(entries.begin(), entries.end(), [name](const ZipEntryInfo& entry) { return entry.name == name; });
	};
	for (const char* name : {"BundleConfig.pb", "base/manifest/AndroidManifest.xml", "base/resources.pb", "base/dex/classes.dex",
							 "base/lib/x86_64/libShalltearPlayer.so", "base/assets/Data/Content.slpak",
							 "BUNDLE-METADATA/com.android.tools.build.debugsymbols/x86_64/libShalltearPlayer.so.dbg"}) {
		EXPECT_TRUE(has(name)) << name;
	}
	EXPECT_TRUE(std::any_of(entries.begin(), entries.end(), [](const ZipEntryInfo& entry) {
		return entry.name.starts_with("META-INF/") && entry.name.ends_with(".RSA");
	}));
	EXPECT_NE(build.log.find("bundletool validate"), str::npos) << build.log;
	EXPECT_NE(build.log.find("verified (version code 7 of com.shalltear.pocketbundle)"), str::npos) << build.log;
	EXPECT_EQ(build.log.find(ANDROID_UPLOAD_PASSWORD), str::npos) << build.log;

	Vector<ZipEntryInfo> symbols{GetMemoryResource(MemTag::Debug)};
	ASSERT_TRUE(ReadZipDirectory((build.project / "Builds" / "Store" / "PocketBundle-symbols.zip").generic_string(), symbols, error)) << error;
	ASSERT_EQ(symbols.size(), 1u);
	EXPECT_EQ(symbols[0].name, "x86_64/libShalltearPlayer.so.dbg");
}

TEST_F(PlayerBuildIntegrationTest, AndroidGradleBuildHasTheProjectsClass) {
	const auto& build = BuildAndroidGradle();
	if (!build.skip.empty()) {
		GTEST_SKIP() << build.skip;
	}
	ASSERT_EQ(build.exitCode, 0) << build.log;
	ASSERT_TRUE(std::filesystem::is_regular_file(build.package)) << build.log;
	ZipReader reader;
	str error;
	ASSERT_TRUE(reader.Open(build.package.generic_string(), error)) << error;
	bool probe = false;
	bool activity = false;
	Vector<u8> bytes{GetMemoryResource(MemTag::Debug)};
	for (const ZipEntryInfo& entry : reader.GetEntries()) {
		if (!entry.name.starts_with("classes") || !entry.name.ends_with(".dex")) {
			continue;
		}
		ASSERT_TRUE(reader.Read(entry, bytes, error)) << error;
		const std::string_view dex(reinterpret_cast<const char*>(bytes.data()), bytes.size());
		probe = probe || dex.find("Lcom/shalltear/pocketgradle/Probe;") != std::string_view::npos;
		activity = activity || dex.find("Ldev/shalltear/player/PlayerActivity;") != std::string_view::npos;
	}
	EXPECT_TRUE(probe) << build.log;
	EXPECT_TRUE(activity) << build.log;
	EXPECT_NE(build.log.find("Gradle assemble"), str::npos) << build.log;
	EXPECT_NE(build.log.find("verified (version code 5 of com.shalltear.pocketgradle)"), str::npos) << build.log;
	EXPECT_TRUE(std::filesystem::is_regular_file(build.project / "Android" / "dependencies.gradle.kts"));
}

TEST_F(PlayerBuildIntegrationTest, AndroidCrashFrameIsSymbolized) {
	const auto& build = BuildAndroidPlayer();
	if (!build.skip.empty()) {
		GTEST_SKIP() << build.skip;
	}
	ASSERT_EQ(build.exitCode, 0) << build.log;
	const str symbolizer = AndroidCrashes::FindSymbolizer({});
	ASSERT_FALSE(symbolizer.empty());
	AndroidCrashes::Symbols symbols;
	AndroidCrashes::IndexSymbols((build.project / "Library" / "Player").generic_string(), symbols);
	ASSERT_EQ(symbols.libraries.size(), 1u);
	const str library = symbols.libraries.begin()->second;

	int exitCode = -1;
	const str nm = (std::filesystem::path(symbolizer).parent_path() / ("llvm-nm" SLT_TEST_EXE_SUFFIX)).generic_string();
	const str listed = RunCommand("\"" + nm + "\" --defined-only \"" + library + "\"", exitCode);
	ASSERT_EQ(exitCode, 0) << listed;
	const size_t mark = listed.find(" T JNI_OnLoad");
	ASSERT_NE(mark, str::npos) << listed.substr(0, 2000);
	const size_t begin = listed.rfind('\n', mark);
	const u64 address = std::stoull(listed.substr(begin == str::npos ? 0 : begin + 1, mark - (begin == str::npos ? 0 : begin + 1)), nullptr, 16);

	AndroidCrashes::Dump dump;
	AndroidCrashes::Frame frame;
	ASSERT_TRUE(AndroidCrashes::ParseFrame(std::format("#00 pc {:016x}  /data/app/~~x==/com.shalltear.pocketprobe-y==/base.apk!libShalltearPlayer.so "
													   "(offset 0x4000) (BuildId: {})",
													   address + 4, symbols.libraries.begin()->first),
										   frame));
	dump.frames.push_back(frame);
	Vector<AndroidCrashes::Row> rows;
	AndroidCrashes::Describe(dump, symbols, symbolizer, rows);
	ASSERT_EQ(rows.size(), 1u);
	EXPECT_EQ(rows[0].text.rfind("#00 JNI_OnLoad", 0), 0u) << rows[0].text;
}

TEST_F(PlayerBuildIntegrationTest, WebPipelineWritesAFolder) {
	const auto& build = BuildWebPlayer();
	if (!build.skip.empty()) {
		GTEST_SKIP() << build.skip;
	}
	ASSERT_EQ(build.exitCode, 0) << build.log;
	EXPECT_EQ(build.rebuildExitCode, 0) << build.rebuildLog;
	for (const char* name : {"index.html", "isolation.js", "_headers", "manifest.webmanifest"}) {
		EXPECT_TRUE(std::filesystem::is_regular_file(build.folder / name)) << name;
	}
	EXPECT_FALSE(std::filesystem::exists(build.folder / "Data"));
	EXPECT_FALSE(std::filesystem::exists(build.folder / "ShalltearStart.js"));
	const str page = ReadAllBytes(build.folder / "index.html");
	const size_t at = page.find("<script src=\"Build/");
	ASSERT_NE(at, str::npos) << page;
	const str id = page.substr(at + 19, 16);
	const std::filesystem::path folder = build.folder / "Build" / id;
	for (const char* name : {"ShalltearLoader.js", "PagedProbe.js", "PagedProbe.wasm", "Content.Desktop.slpak", "Content.Mobile.slpak", "THIRD-PARTY-NOTICES.txt"}) {
		EXPECT_TRUE(std::filesystem::is_regular_file(folder / name)) << name;
	}
	EXPECT_EQ(ReadAllBytes(folder / "PagedProbe.wasm").substr(0, 4), str("\0asm", 4));
	const str notices = ReadAllBytes(folder / "THIRD-PARTY-NOTICES.txt");
	EXPECT_NE(notices.find("Emdawnwebgpu (Dawn's webgpu.h for the web)"), str::npos);
	EXPECT_EQ(notices.find("mingw-w64"), str::npos);
	EXPECT_FALSE(std::filesystem::exists(build.folder / "THIRD-PARTY-NOTICES.txt"));
	std::error_code ec;
	for (std::filesystem::recursive_directory_iterator it(build.folder, ec), end; !ec && it != end; it.increment(ec)) {
		EXPECT_NE(it->path().extension(), ".dll") << it->path().generic_string();
	}
	EXPECT_NE(page.find("<title>PagedProbe</title>"), str::npos) << page;
	EXPECT_NE(page.find("<script src=\"Build/" + id + "/ShalltearLoader.js\" data-module=\"PagedProbe\" data-families=\"Desktop Mobile\" data-isolation=\"1\""),
			  str::npos)
		<< page;
	EXPECT_NE(page.find("data-caching=\"1\""), str::npos) << page;
	const size_t listed = page.find("data-files=\"");
	ASSERT_NE(listed, str::npos) << page;
	const str downloads = page.substr(listed + 12, page.find('"', listed + 12) - listed - 12);
	EXPECT_EQ(std::count(downloads.begin(), downloads.end(), ' '), 2) << downloads;
	for (const char* name : {"PagedProbe.wasm", "Content.Desktop.slpak", "Content.Mobile.slpak"}) {
		const str entry = std::format("{}:{}:", name, std::filesystem::file_size(folder / name));
		EXPECT_NE(downloads.find(entry), str::npos) << entry << " in " << downloads;
	}
	EXPECT_EQ(page.find("{{SHALLTEAR_"), str::npos) << page;
	EXPECT_NE(build.rebuildLog.find("older build(s) kept in Build"), str::npos) << build.rebuildLog;
	const str report = ReadAllBytes(BuildPipeline::GetCookReportPath(build.project.generic_string(), "Page"));
	EXPECT_NE(report.find("\"compression\": 2"), str::npos) << report;
}

TEST_F(PlayerBuildIntegrationTest, ShippingFolderHasNoSymbols) {
	const auto& build = BuildWebPlayer();
	if (!build.skip.empty()) {
		GTEST_SKIP() << build.skip;
	}
	if (_config == "Debug") {
		GTEST_SKIP() << "Debug modules have a name section (DevelopmentModuleKeepsNames)";
	}
	ASSERT_EQ(build.exitCode, 0) << build.log;
	const str page = ReadAllBytes(build.folder / "index.html");
	const size_t at = page.find("<script src=\"Build/");
	ASSERT_NE(at, str::npos) << page;
	const str id = page.substr(at + 19, 16);
	const Vector<str> sections = WebPage::CustomSectionNames(ReadAllBytes(build.folder / "Build" / id / "PagedProbe.wasm"));
	EXPECT_EQ(std::find(sections.begin(), sections.end(), "name"), sections.end());
	EXPECT_EQ(std::find(sections.begin(), sections.end(), "external_debug_info"), sections.end());
	std::error_code ec;
	for (std::filesystem::recursive_directory_iterator it(build.folder, ec), end; !ec && it != end; it.increment(ec)) {
		const str name = it->path().filename().generic_string();
		EXPECT_FALSE(name.ends_with(".debug.wasm") || name.ends_with(".symbols")) << it->path().generic_string();
	}
	const str tree = BuildPipeline::GetIntermediateDirectory(build.project.generic_string(), "Page");
	WebSymbols::BuildSymbols symbols;
	ASSERT_TRUE(WebSymbols::ReadBuildSymbols(tree, build.folder.generic_string(), symbols));
	EXPECT_TRUE(symbols.debugFile.empty());
	EXPECT_TRUE(std::any_of(symbols.names.begin(), symbols.names.end(), [](const auto& entry) { return entry.second.find("main") != str::npos; }));
}

TEST_F(PlayerBuildIntegrationTest, DevelopmentModuleKeepsNames) {
	const auto& build = BuildWebPlayer(true);
	if (!build.skip.empty()) {
		GTEST_SKIP() << build.skip;
	}
	ASSERT_EQ(build.exitCode, 0) << build.log;
	const str page = ReadAllBytes(build.folder / "index.html");
	const size_t at = page.find("<script src=\"Build/");
	ASSERT_NE(at, str::npos) << page;
	const str id = page.substr(at + 19, 16);
	const Vector<str> sections = WebPage::CustomSectionNames(ReadAllBytes(build.folder / "Build" / id / "PagedProbe.wasm"));
	EXPECT_NE(std::find(sections.begin(), sections.end(), "name"), sections.end());
	EXPECT_NE(std::find(sections.begin(), sections.end(), "external_debug_info"), sections.end());
	EXPECT_FALSE(std::filesystem::exists(build.folder / "Build" / id / "PagedProbe.wasm.debug.wasm"));
	const str tree = BuildPipeline::GetIntermediateDirectory(build.project.generic_string(), "Page");
	WebSymbols::BuildSymbols symbols;
	ASSERT_TRUE(WebSymbols::ReadBuildSymbols(tree, build.folder.generic_string(), symbols));
	EXPECT_EQ(symbols.debugFile, tree + "/PagedProbe.wasm.debug.wasm");
}

TEST_F(PlayerBuildIntegrationTest, WebPlayerRunsInABrowser) {
	const auto& build = BuildWebPlayer();
	if (!build.skip.empty()) {
		GTEST_SKIP() << build.skip;
	}
	ASSERT_EQ(build.exitCode, 0) << build.log;
	const str checkout = WebToolchain::FindCheckout();
	bool browser = false;
	std::error_code ec;
	for (std::filesystem::directory_iterator it(std::filesystem::path(checkout) / "External" / "Prebuilt" / "web" / "chrome", ec), end; !ec && it != end;
		 it.increment(ec)) {
		browser = browser || std::filesystem::is_regular_file(it->path() / ".fetched", ec);
	}
	if (!browser) {
		GTEST_SKIP() << "no Chrome for Testing (python Scripts/fetch_prebuilt.py --web-test)";
	}
	if (std::string_view(SLT_TEST_HOST_TARGET) == "Linux") {
		GTEST_SKIP() << "Linux Chrome for Testing presents no WebGPU canvas from SwiftShader";
	}
	const str command = std::format("\"{}\" \"{}/Scripts/web_run.py\" \"{}\" --browser cft \"--args=--frames 120\" --timeout 120 --log \"{}/web.log\"",
									WebToolchain::FindPython(WebToolchain::DiscoverInCheckout()), checkout, build.folder.generic_string(), Root());
	int exitCode = -1;
	const str output = RunCommand(command, exitCode);
	EXPECT_EQ(exitCode, 0) << output;
	EXPECT_NE(output.find("player exited after"), str::npos) << output;
	EXPECT_FALSE(std::filesystem::exists(build.folder / "Testing"));
}

TEST_F(WebLoaderTest, PlainServerIsolatesAfterOneReload) {
	const auto& build = BuildWebPlayer();
	const str skip = build.skip.empty() ? BrowserSkip() : build.skip;
	if (!skip.empty()) {
		GTEST_SKIP() << skip;
	}
	ASSERT_EQ(build.exitCode, 0) << build.log;
	int exitCode = -1;
	const str output = RunPage(build.folder, "--no-isolation \"--args=--frames 120\"", exitCode);
	EXPECT_EQ(exitCode, 0) << output;
	EXPECT_NE(output.find("player exited after"), str::npos) << output;
}

TEST_F(WebLoaderTest, WorkerOffShowsTheIsolationMessage) {
	const auto& build = BuildWebPlayer();
	const str skip = build.skip.empty() ? BrowserSkip() : build.skip;
	if (!skip.empty()) {
		GTEST_SKIP() << skip;
	}
	ASSERT_EQ(build.exitCode, 0) << build.log;
	const std::filesystem::path folder = CopyFolder(build.folder, "worker-off");
	str page = ReadAllBytes(folder / "index.html");
	const size_t at = page.find("data-isolation=\"1\"");
	ASSERT_NE(at, str::npos) << page;
	page.replace(at, 18, "data-isolation=\"0\"");
	std::ofstream(folder / "index.html", std::ios::binary) << page;
	int exitCode = 0;
	const str output = RunPage(folder, "--no-isolation", exitCode);
	EXPECT_NE(exitCode, 0) << output;
	EXPECT_NE(output.find("This page isn't cross-origin isolated. The server must send the Cross-Origin-Opener-Policy and Cross-Origin-Embedder-Policy headers."),
			  str::npos)
		<< output;
}

TEST_F(WebLoaderTest, WrongContentTypeStillStarts) {
	const auto& build = BuildWebPlayer();
	const str skip = build.skip.empty() ? BrowserSkip() : build.skip;
	if (!skip.empty()) {
		GTEST_SKIP() << skip;
	}
	ASSERT_EQ(build.exitCode, 0) << build.log;
	int exitCode = -1;
	const str output = RunPage(build.folder, "--wasm-type application/octet-stream \"--args=--frames 120\"", exitCode);
	EXPECT_EQ(exitCode, 0) << output;
	EXPECT_NE(output.find("player exited after"), str::npos) << output;
}

TEST_F(WebLoaderTest, FailedDownloadOffersRetry) {
	const auto& build = BuildWebPlayer();
	const str skip = build.skip.empty() ? BrowserSkip() : build.skip;
	if (!skip.empty()) {
		GTEST_SKIP() << skip;
	}
	ASSERT_EQ(build.exitCode, 0) << build.log;
	const std::filesystem::path session = std::filesystem::path(Root()) / "retry.json";
	std::ofstream(session, std::ios::binary) << "[{ \"after\": 3000, \"press\": \"#shalltear-error [data-shalltear-retry]\" }]\n";
	int exitCode = -1;
	const str output = RunPage(build.folder, "--fail-once .slpak --session \"" + session.generic_string() + "\" \"--args=--frames 120\"", exitCode);
	EXPECT_EQ(exitCode, 0) << output;
	EXPECT_NE(output.find("The download failed (503)."), str::npos) << output;
	EXPECT_NE(output.find("player exited after"), str::npos) << output;
}

TEST_F(WebLoaderTest, MissingAdapterShowsTheFloorMessage) {
	const auto& build = BuildWebPlayer();
	const str skip = build.skip.empty() ? BrowserSkip() : build.skip;
	if (!skip.empty()) {
		GTEST_SKIP() << skip;
	}
	ASSERT_EQ(build.exitCode, 0) << build.log;
	int exitCode = 0;
	const str output = RunPage(build.folder, "--browser-arg=--disable-gpu", exitCode);
	EXPECT_NE(exitCode, 0) << output;
	EXPECT_NE(output.find("This browser can't run the game (a WebGPU adapter is missing). Use Chrome or Edge "), str::npos) << output;
}

TEST_F(WebLoaderTest, ReturningVisitReadsStoredContent) {
	const auto& build = BuildWebPlayer();
	const str skip = build.skip.empty() ? BrowserSkip() : build.skip;
	if (!skip.empty()) {
		GTEST_SKIP() << skip;
	}
	ASSERT_EQ(build.exitCode, 0) << build.log;
	int exitCode = -1;
	const str output = RunPage(build.folder, "--reload --log-requests \"--args=--frames 120\"", exitCode);
	EXPECT_EQ(exitCode, 0) << output;
	EXPECT_EQ(ContentRequests(output), (Vector<u32>{1u, 0u})) << output;
	EXPECT_EQ(Count(output, "player exited after"), 2u) << output;
}

TEST_F(WebLoaderTest, CachingOffDownloadsEachVisit) {
	const auto& build = BuildWebPlayer(false, false);
	const str skip = build.skip.empty() ? BrowserSkip() : build.skip;
	if (!skip.empty()) {
		GTEST_SKIP() << skip;
	}
	ASSERT_EQ(build.exitCode, 0) << build.log;
	const std::filesystem::path folder = CopyFolder(build.folder, "caching-off");
	ASSERT_TRUE(WritePage(folder, "on.html", "data-caching=\"0\"", "data-caching=\"1\""));
	int exitCode = -1;
	const str output = RunPage(folder, "--page on.html --then index.html --then on.html --log-requests \"--args=--frames 120\"", exitCode);
	EXPECT_EQ(exitCode, 0) << output;
	EXPECT_EQ(ContentRequests(output), (Vector<u32>{1u, 1u, 1u})) << output;
	EXPECT_EQ(Count(output, "player exited after"), 3u) << output;
}

TEST_F(WebLoaderTest, NewContentReplacesStoredContent) {
	const auto& build = BuildWebPlayer();
	const str skip = build.skip.empty() ? BrowserSkip() : build.skip;
	if (!skip.empty()) {
		GTEST_SKIP() << skip;
	}
	ASSERT_EQ(build.exitCode, 0) << build.log;
	const std::filesystem::path folder = CopyFolder(build.folder, "new-content");
	str page = ReadAllBytes(folder / "index.html");
	u32 changed = 0;
	for (size_t at = page.find(".slpak:"); at != str::npos; at = page.find(".slpak:", at + 1)) {
		const size_t hash = page.find(':', at + 7);
		ASSERT_NE(hash, str::npos) << page;
		page.replace(hash + 1, 16, "0123456789abcdef");
		++changed;
	}
	EXPECT_EQ(changed, 2u) << page;
	std::ofstream(folder / "changed.html", std::ios::binary) << page;
	int exitCode = -1;
	const str output = RunPage(folder, "--then changed.html --then index.html --log-requests \"--args=--frames 120\"", exitCode);
	EXPECT_EQ(exitCode, 0) << output;
	EXPECT_EQ(ContentRequests(output), (Vector<u32>{1u, 1u, 1u})) << output;
	EXPECT_EQ(Count(output, "player exited after"), 3u) << output;
}

TEST_F(WebLoaderTest, ModuleUpdateReusesStoredContent) {
	const auto& build = BuildWebPlayer();
	const str skip = build.skip.empty() ? BrowserSkip() : build.skip;
	if (!skip.empty()) {
		GTEST_SKIP() << skip;
	}
	ASSERT_EQ(build.exitCode, 0) << build.log;
	const std::filesystem::path folder = CopyFolder(build.folder, "module-update");
	const str page = ReadAllBytes(folder / "index.html");
	const size_t at = page.find("<script src=\"Build/");
	ASSERT_NE(at, str::npos) << page;
	const str id = page.substr(at + 19, 16);
	const str next = id == "fedcba9876543210" ? str("0123456789abcdef") : str("fedcba9876543210");
	std::error_code ec;
	std::filesystem::copy(folder / "Build" / id, folder / "Build" / next, std::filesystem::copy_options::recursive, ec);
	ASSERT_FALSE(ec) << ec.message();
	ASSERT_TRUE(WritePage(folder, "update.html", "Build/" + id + "/", "Build/" + next + "/"));
	int exitCode = -1;
	const str output = RunPage(folder, "--then update.html --log-requests \"--args=--frames 120\"", exitCode);
	EXPECT_EQ(exitCode, 0) << output;
	EXPECT_EQ(ContentRequests(output), (Vector<u32>{1u, 0u})) << output;
	EXPECT_NE(output.find("[web_run] GET Build/" + next + "/PagedProbe.wasm 200"), str::npos) << output;
	EXPECT_EQ(Count(output, "player exited after"), 2u) << output;
}

TEST_F(WebLoaderTest, UnreadableStorageStillLoads) {
	const auto& build = BuildWebPlayer();
	const str skip = build.skip.empty() ? BrowserSkip() : build.skip;
	if (!skip.empty()) {
		GTEST_SKIP() << skip;
	}
	ASSERT_EQ(build.exitCode, 0) << build.log;
	const std::filesystem::path folder = CopyFolder(build.folder, "unreadable-storage");
	ASSERT_TRUE(WritePage(folder, "blocked.html", "<script src=\"Build/",
						  "<script>addEventListener(\"unhandledrejection\", (event) => fetch(\"/log\", { method: \"POST\", body: `[page] unhandled "
						  "${event.reason}` }));\nObject.defineProperty(self, \"caches\", { get() { throw new DOMException(\"The operation is "
						  "insecure.\", \"SecurityError\"); } });</script>\n<script src=\"Build/"));
	int exitCode = -1;
	const str output = RunPage(folder, "--page blocked.html --reload --log-requests \"--args=--frames 120\"", exitCode);
	EXPECT_EQ(exitCode, 0) << output;
	EXPECT_EQ(ContentRequests(output), (Vector<u32>{1u, 1u})) << output;
	EXPECT_EQ(Count(output, "player exited after"), 2u) << output;
	EXPECT_EQ(output.find("[page] unhandled"), str::npos) << output;
}

TEST_F(WebLoaderTest, NoStoreAnswerStoresNothing) {
	const auto& build = BuildWebPlayer();
	const str skip = build.skip.empty() ? BrowserSkip() : build.skip;
	if (!skip.empty()) {
		GTEST_SKIP() << skip;
	}
	ASSERT_EQ(build.exitCode, 0) << build.log;
	int exitCode = -1;
	const str output = RunPage(build.folder, "--no-store --reload --log-requests \"--args=--frames 120\"", exitCode);
	EXPECT_EQ(exitCode, 0) << output;
	EXPECT_EQ(ContentRequests(output), (Vector<u32>{1u, 1u})) << output;
	EXPECT_EQ(Count(output, "player exited after"), 2u) << output;
}

TEST_F(WebLoaderTest, StallShowsRetryUntilBytesResume) {
	const auto& build = BuildWebPlayer();
	const str skip = build.skip.empty() ? BrowserSkip() : build.skip;
	if (!skip.empty()) {
		GTEST_SKIP() << skip;
	}
	ASSERT_EQ(build.exitCode, 0) << build.log;
	const std::filesystem::path session = std::filesystem::path(Root()) / "watch.json";
	std::ofstream(session, std::ios::binary) << "[{ \"watch\": [\"shalltear-error\"] }]\n";
	int exitCode = -1;
	const str output = RunPage(build.folder, "--stall .slpak:65536:25 --session \"" + session.generic_string() + "\" \"--args=--frames 120\"", exitCode);
	EXPECT_EQ(exitCode, 0) << output;
	const Vector<str> states = SessionLines(output, "[session] shalltear-error ");
	const auto shown = std::find(states.begin(), states.end(), "text The download stalled.");
	ASSERT_NE(shown, states.end()) << output;
	EXPECT_NE(std::find(states.begin(), shown, "shown"), shown) << output;
	EXPECT_EQ(states.back(), "hidden") << output;
	EXPECT_NE(output.find("player exited after"), str::npos) << output;
}

TEST_F(WebLoaderTest, EncodedModuleProgressEndsAtLastByte) {
	const auto& build = BuildWebPlayer();
	const str skip = build.skip.empty() ? BrowserSkip() : build.skip;
	if (!skip.empty()) {
		GTEST_SKIP() << skip;
	}
	ASSERT_EQ(build.exitCode, 0) << build.log;
	const std::filesystem::path session = std::filesystem::path(Root()) / "watch.json";
	std::ofstream(session, std::ios::binary) << "[{ \"watch\": [\"shalltear-progress\"] }]\n";
	int exitCode = -1;
	const str output = RunPage(build.folder, "--encode .wasm --session \"" + session.generic_string() + "\" \"--args=--frames 120\"", exitCode);
	EXPECT_EQ(exitCode, 0) << output;
	Vector<u32> shown{GetMemoryResource(MemTag::Editor)};
	for (const str& state : SessionLines(output, "[session] shalltear-progress text ")) {
		if (!state.empty()) {
			shown.push_back(static_cast<u32>(std::stoul(state)));
		}
	}
	ASSERT_GE(shown.size(), 3u) << output;
	EXPECT_TRUE(std::is_sorted(shown.begin(), shown.end())) << output;
	EXPECT_EQ(shown.back(), 100u) << output;
	EXPECT_EQ(std::count(shown.begin(), shown.end(), 100u), 1) << output;
}

TEST_F(WebLoaderTest, ShortContentOffersRetry) {
	const auto& build = BuildWebPlayer();
	const str skip = build.skip.empty() ? BrowserSkip() : build.skip;
	if (!skip.empty()) {
		GTEST_SKIP() << skip;
	}
	ASSERT_EQ(build.exitCode, 0) << build.log;
	const std::filesystem::path session = std::filesystem::path(Root()) / "retry.json";
	std::ofstream(session, std::ios::binary) << "[{ \"after\": 3000, \"press\": \"#shalltear-error [data-shalltear-retry]\" }]\n";
	int exitCode = -1;
	const str output =
		RunPage(build.folder, "--cut .slpak:65536 --log-requests --session \"" + session.generic_string() + "\" \"--args=--frames 120\"", exitCode);
	EXPECT_EQ(exitCode, 0) << output;
	const str page = ReadAllBytes(build.folder / "index.html");
	const size_t at = page.find("<script src=\"Build/");
	ASSERT_NE(at, str::npos) << page;
	const str size = std::to_string(std::filesystem::file_size(build.folder / "Build" / page.substr(at + 19, 16) / "Content.Desktop.slpak"));
	EXPECT_NE(output.find("The download failed (65536 of " + size + " B)."), str::npos) << output;
	EXPECT_EQ(ContentRequests(output), (Vector<u32>{2u})) << output;
	EXPECT_NE(output.find("player exited after"), str::npos) << output;
}
