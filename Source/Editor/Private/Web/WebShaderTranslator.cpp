#include "Web/WebShaderTranslator.h"

#include "Shalltear/Core/FileSystem.h"
#include "Shalltear/Core/Graphics/ShaderTranslators.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/StringHash.h"
#include "Shalltear/Editor/ChildProcess.h"

#include "Web/WebToolchain.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <mutex>
#include <random>
#include <system_error>
#include <thread>

namespace Shalltear::WebShaderTranslator {

	namespace {

		namespace fs = std::filesystem;

		constexpr std::string_view TintArguments = "--input-format spirv --format wgsl --allow-non-uniform-derivatives";
		constexpr std::chrono::seconds TintDeadline{60};

		char _owner = 0;
		std::mutex _programMutex;
		str _program;
		std::atomic<u64> _sequence{0};

		str GetProgram() {
			std::lock_guard lock(_programMutex);
			return _program;
		}

		u64 GetProcessTag() {
			static const u64 tag = (static_cast<u64>(std::random_device{}()) << 32) ^ static_cast<u64>(std::random_device{}());
			return tag;
		}

		fs::path GetScratchFolder() {
			const Path project = FileSystem::Resolve(Path("project://Library/ShaderTranslation"));
			if (project.ToString().find("://") == str::npos) {
				return fs::path(project.ToString());
			}
			std::error_code ec;
			return fs::absolute(fs::path("Library") / "ShaderTranslation", ec);
		}

		bool WriteBytes(const fs::path& path, std::span<const u8> bytes) {
			std::ofstream stream(path, std::ios::binary | std::ios::trunc);
			stream.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
			return static_cast<bool>(stream);
		}

		bool ReadBytes(const fs::path& path, Vector<u8>& out) {
			std::ifstream stream(path, std::ios::binary);
			if (!stream) {
				return false;
			}
			out.assign(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
			return true;
		}

		str JoinLines(const Vector<str>& lines) {
			str joined;
			for (const str& line : lines) {
				if (!joined.empty()) {
					joined += '\n';
				}
				joined += line;
			}
			return joined;
		}

	} // anonymous namespace

	bool Translate(std::span<const u8> spirv, Vector<u8>& outWGSL, str& outError) {
		outWGSL.clear();
		const str program = GetProgram();
		if (program.empty()) {
			outError = "Tint isn't installed";
			return false;
		}
		std::error_code ec;
		const fs::path folder = GetScratchFolder();
		fs::create_directories(folder, ec);
		const str stem = std::format("{:016x}-{}", GetProcessTag(), _sequence.fetch_add(1, std::memory_order_relaxed));
		const fs::path input = folder / fs::path(stem + ".spv");
		const fs::path output = folder / fs::path(stem + ".wgsl");
		auto removeFiles = [&] {
			fs::remove(input, ec);
			fs::remove(output, ec);
		};
		if (!WriteBytes(input, spirv)) {
			outError = std::format("couldn't write {}", input.generic_string());
			removeFiles();
			return false;
		}

		const str command = std::format("{} {} -o {} {}", QuoteCommandArgument(program), TintArguments, QuoteCommandArgument(output.generic_string()),
										QuoteCommandArgument(input.generic_string()));
		ChildProcess child;
		if (!child.Start(command, folder.generic_string())) {
			outError = "Tint couldn't be started";
			removeFiles();
			return false;
		}
		i32 exitCode = -1;
		const auto deadline = std::chrono::steady_clock::now() + TintDeadline;
		bool finished = false;
		while (!(finished = child.TryFinish(exitCode)) && std::chrono::steady_clock::now() < deadline) {
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		if (!finished) {
			child.Kill();
		}
		Vector<str> lines{GetMemoryResource(MemTag::Editor)};
		child.DrainLines(lines);

		const bool translated = finished && exitCode == 0 && ReadBytes(output, outWGSL) && !outWGSL.empty();
		if (!translated) {
			outWGSL.clear();
			if (!finished) {
				outError = std::format("Tint didn't finish in {} s", TintDeadline.count());
			} else {
				outError = lines.empty() ? std::format("Tint exited with {}", exitCode) : JoinLines(lines);
			}
		}
		removeFiles();
		return translated;
	}

	bool Install() {
		WebToolchain::Versions versions;
		str checkout;
		str error;
		if (!WebToolchain::LoadVersions(versions, checkout, error)) {
			return false;
		}
		const str program = WebToolchain::FindTint(WebToolchain::Discover(versions, WebToolchain::GetDefaultDiscovery(checkout)));
		if (program.empty()) {
			return false;
		}
		ShaderTranslators::UnregisterOwnedBy(&_owner);
		{
			std::lock_guard lock(_programMutex);
			_program = program;
		}
		const str identity = std::format("tint {} {}", versions.dawnTag, TintArguments);
		return ShaderTranslators::Register(ShaderTarget::WGSL, &Translate, StringHash(std::string_view(identity)).GetValue(), &_owner);
	}

	void Uninstall() {
		ShaderTranslators::UnregisterOwnedBy(&_owner);
		std::lock_guard lock(_programMutex);
		_program.clear();
	}

} // namespace Shalltear::WebShaderTranslator
