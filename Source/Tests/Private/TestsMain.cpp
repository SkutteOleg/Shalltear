#include "TestsPCH.h"

#include "PrebuiltTestShaders.h"
#include "TestHelperProcess.h"
#include "TestPlatform.h"

#include "Graphics/PrebuiltShaders.h"
#include "Input/TextInputInternal.h"

#include "Shalltear/Core/Asset/ImportTier.h"
#include "Shalltear/Core/FileSystem.h"

#include "Shalltear/Editor/ChildProcess.h"

#include "Metal/MetalShaderTranslator.h"

#include "ImportPipeline.h"
#include "Graphs.h"
#include "NodeShader.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <thread>

namespace TestPlatform {

	str FindSiblingEditorExecutable(const str& executablePath) {
		if (executablePath.empty()) {
			return {};
		}
		const std::filesystem::path dir = std::filesystem::path(executablePath).parent_path();
		std::error_code ec;
		const std::filesystem::path bundled = dir / "Shalltear.app" / "Contents" / "MacOS" / "Shalltear";
		if (std::filesystem::is_regular_file(bundled, ec)) {
			return bundled.generic_string();
		}
		return (dir / ("Shalltear" SLT_TEST_EXE_SUFFIX)).generic_string();
	}

} // namespace TestPlatform

namespace {

	const int _IMPORT_PIPELINE_TOKEN = 0;
	const int _NODE_SHADER_TOKEN = 0;
	const int _GRAPHS_TOKEN = 0;

	class ImportPipelineEnvironment : public ::testing::Environment {
	public:
		void SetUp() override {
			Shalltear::RegisterImportPipeline(&_IMPORT_PIPELINE_TOKEN);
			Shalltear::RegisterGraphs(&_GRAPHS_TOKEN);
			Shalltear::RegisterNodeShader(&_NODE_SHADER_TOKEN);
		}
	};

	class PendingTypeRegistrationEnvironment : public ::testing::Environment {
	public:
		void SetUp() override {
			Shalltear::TypeRegistry::RegisterPendingTypes();
		}
	};

	class PrebuiltShaderEnvironment : public ::testing::Environment {
	public:
		void SetUp() override {
			const Shalltear::Path file(PrebuiltTestShaders::FILE_NAME);
			if (TestPlatform::CompilesShaders() || !Shalltear::FileSystem::Exists(file)) {
				return;
			}
			Shalltear::str error;
			if (!Shalltear::PrebuiltShaders::Mount(file, error)) {
				std::printf("%s (shader imports fail without a compiler)\n", error.c_str());
			}
		}

		void TearDown() override { Shalltear::PrebuiltShaders::Unmount(); }
	};

	class MetalShaderTranslatorEnvironment : public ::testing::Environment {
	public:
		void SetUp() override {
			if (TestPlatform::CompilesShaders()) {
				Shalltear::MetalShaderTranslator::Install();
			}
		}

		void TearDown() override { Shalltear::MetalShaderTranslator::Uninstall(); }
	};

} // anonymous namespace

void Shalltear::TestHelpers::RestoreNodeShader() {
	Shalltear::RegisterNodeShader(&_NODE_SHADER_TOKEN);
}

int Shalltear::TestHelpers::RunTestBinary(int argc, char** argv) {
	for (int arg = 1; arg < argc; ++arg) {
		if (std::strcmp(argv[arg], Shalltear::TestHelpers::PRINT_ENVIRONMENT_FLAG) == 0) {
			for (int name = arg + 1; name < argc; ++name) {
				std::printf("%s=%s\n", argv[name], TestPlatform::GetEnvironment(argv[name]).c_str());
			}
			return 0;
		}
		if (std::strcmp(argv[arg], Shalltear::TestHelpers::EXIT_FLAG) == 0) {
			if (arg + 3 < argc) {
				std::printf("%s\n", argv[arg + 3]);
				std::fflush(stdout);
			}
			std::this_thread::sleep_for(std::chrono::seconds(arg + 2 < argc ? std::atoi(argv[arg + 2]) : 0));
			return arg + 1 < argc ? std::atoi(argv[arg + 1]) : 0;
		}
		if (std::strcmp(argv[arg], Shalltear::TestHelpers::START_DETACHED_FLAG) == 0) {
			Shalltear::str command;
			for (int part = arg + 1; part < argc; ++part) {
				command += (command.empty() ? "" : " ") + Shalltear::QuoteCommandArgument(argv[part]);
			}
			return Shalltear::StartDetachedProcess(command, {}) ? 0 : 1;
		}
		if (std::strcmp(argv[arg], Shalltear::TestHelpers::REFLECTION_STARTUP_FLAG) == 0) {
			return Shalltear::TestHelpers::RunReflectionStartupProbe();
		}
		if (std::strcmp(argv[arg], Shalltear::TestHelpers::COOK_TEST_SHADERS_FLAG) == 0) {
			return Shalltear::TestHelpers::CookTestShaders(arg + 1 < argc ? argv[arg + 1] : nullptr,
														   arg + 2 < argc ? argv[arg + 2] : nullptr);
		}
#ifdef SLT_TEST_CSHARP_AOT
		if (std::strcmp(argv[arg], Shalltear::TestHelpers::CSHARP_AOT_HOST_FLAG) == 0) {
			return Shalltear::TestHelpers::RunCSharpAOTHost(arg + 1 < argc ? argv[arg + 1] : nullptr);
		}
		if (std::strcmp(argv[arg], Shalltear::TestHelpers::CSHARP_AOT_COMPONENTS_FLAG) == 0) {
			return Shalltear::TestHelpers::RunCSharpAOTComponents(arg + 1 < argc ? argv[arg + 1] : nullptr);
		}
		if (std::strcmp(argv[arg], Shalltear::TestHelpers::CSHARP_AOT_AUDIO_FLAG) == 0) {
			return Shalltear::TestHelpers::RunCSharpAOTAudio(arg + 1 < argc ? argv[arg + 1] : nullptr);
		}
		if (std::strcmp(argv[arg], Shalltear::TestHelpers::CSHARP_AOT_FIELDS_FLAG) == 0) {
			return Shalltear::TestHelpers::RunCSharpAOTFields(arg + 1 < argc ? argv[arg + 1] : nullptr);
		}
#endif
	}
	int helperExitCode = 0;
	if (TestPlatform::RunHelperProcess(argc, argv, helperExitCode)) {
		return helperExitCode;
	}

	::testing::InitGoogleTest(&argc, argv);
	Shalltear::ImportTier::Install();
	if (const Shalltear::TextInputBackend* backend = TestPlatform::DefaultTextInputBackend()) {
		Shalltear::TextInputInternal::InstallBackend(backend);
	}
	::testing::AddGlobalTestEnvironment(new PendingTypeRegistrationEnvironment());
	::testing::AddGlobalTestEnvironment(new ImportPipelineEnvironment());
	::testing::AddGlobalTestEnvironment(new MetalShaderTranslatorEnvironment());
	::testing::AddGlobalTestEnvironment(new PrebuiltShaderEnvironment());
	return RUN_ALL_TESTS();
}

int main(int argc, char** argv) {
	return TestPlatform::RunTestMain(argc, argv, &Shalltear::TestHelpers::RunTestBinary);
}
