#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Types.h"

#include "TestPlatform.h"

#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

namespace Shalltear::AndroidFakeTools {

	inline std::string HostTag() {
		const std::string_view host = SLT_TEST_HOST_TARGET;
		if (host == "Windows") {
			return "windows-x86_64";
		}
		return host == "MacOS" ? "darwin-x86_64" : "linux-x86_64";
	}

	inline std::string Archive(std::string_view file) {
		return std::string("{\"url\": \"file:///unused/") + std::string(file) + "\", \"size\": 1, \"sha256\": \"" + std::string(64, '0') + "\"";
	}

	inline std::string VersionsJSON(std::string_view version) {
		const std::string hosted = std::string("{\"version\": \"") + std::string(version) + "\", \"hosts\": {\"windows\": " + Archive("a.zip") + "}, \"linux\": " +
								   Archive("a.zip") + "}, \"macos\": " + Archive("a.zip") + "}}}";
		const std::string plain = std::string("{\"version\": \"") + std::string(version) + "\", " + Archive("b.zip").substr(1);
		return std::string("{\"minAPI\": 33, \"targetAPI\": 36, \"abis\": [\"arm64-v8a\", \"x86_64\"], ") +
			   "\"license\": {\"id\": \"android-sdk-license\", \"acceptedHash\": \"24333f8a63b6825ea9c5514f83c2829b004d1fee\", \"textSHA256\": \"00\"}, " +
			   "\"ndk\": " + hosted + ", \"buildTools\": " + hosted + ", \"platformTools\": " + hosted + ", \"jdk\": " + hosted + ", " +
			   "\"platform\": {\"api\": 36, \"revision\": 1, " + Archive("p.zip").substr(1) + "}, \"bundletool\": " + plain + "}, \"validationLayer\": " + plain +
			   "}, \"gradle\": " + plain + "}, \"androidGradlePlugin\": {\"version\": \"9.5.1\"}}";
	}

	inline void Touch(const std::filesystem::path& path, const std::string& text = "x") {
		std::error_code ec;
		std::filesystem::create_directories(path.parent_path(), ec);
		std::ofstream(path, std::ios::binary | std::ios::trunc) << text;
	}

	inline void Tool(const std::filesystem::path& path, const std::filesystem::path& standIn) {
		if (standIn.empty()) {
			Touch(path);
			return;
		}
		std::error_code ec;
		std::filesystem::create_directories(path.parent_path(), ec);
		std::filesystem::copy_file(standIn, path, std::filesystem::copy_options::overwrite_existing, ec);
	}

	inline void WriteLayout(const std::filesystem::path& root, std::string_view version, const std::filesystem::path& standIn = {}) {
		const std::string exe = SLT_TEST_EXE_SUFFIX;
		const std::string required(version);
		const std::filesystem::path buildTools = root / "build-tools" / required;
		Tool(buildTools / ("aapt2" + exe), standIn);
		Tool(buildTools / ("zipalign" + exe), standIn);
		Touch(buildTools / "lib" / "apksigner.jar");
		Touch(buildTools / "lib" / "d8.jar");
		Touch(buildTools / ".fetched", required);
		const std::filesystem::path platform = root / "platforms" / "android-36";
		Touch(platform / "android.jar");
		Touch(platform / ".fetched", "36r1");
		const std::filesystem::path jdk = root / "jdk" / required;
		Tool(jdk / "bin" / ("java" + exe), standIn);
		Tool(jdk / "bin" / ("keytool" + exe), standIn);
		Tool(jdk / "bin" / ("jarsigner" + exe), standIn);
		Touch(jdk / ".fetched", required);
		Touch(root / "bundletool" / ("bundletool-all-" + required + ".jar"));
		Touch(root / "bundletool" / ".fetched", required);
		const std::filesystem::path ndk = root / "ndk" / required;
		Touch(ndk / "toolchains" / "llvm" / "prebuilt" / HostTag() / "sysroot" / "usr" / "include" / "android" / "api-level.h");
		Touch(ndk / ".fetched", required);
	}

	class ScopedToolEnvironment {
	public:
		ScopedToolEnvironment() {
			for (size_t index = 0; index < 3; ++index) {
				_previous[index] = TestPlatform::GetEnvironment(NAMES[index]);
				TestPlatform::SetEnvironment(NAMES[index], "");
			}
		}

		~ScopedToolEnvironment() {
			for (size_t index = 0; index < 3; ++index) {
				TestPlatform::SetEnvironment(NAMES[index], _previous[index]);
			}
		}

		ScopedToolEnvironment(const ScopedToolEnvironment&) = delete;
		ScopedToolEnvironment& operator=(const ScopedToolEnvironment&) = delete;
	private:
		static constexpr const char* NAMES[3] = {"ANDROID_HOME", "ANDROID_SDK_ROOT", "JAVA_HOME"};
		str _previous[3];
	};

} // namespace Shalltear::AndroidFakeTools
