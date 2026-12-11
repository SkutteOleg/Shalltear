#include "WebAOTPackAcquire.h"

#include "SHA512.h"
#include "SystemTools.h"

#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/StringUtil.h"

#include "Shalltear/Editor/ArchiveOps.h"

#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <string_view>
#include <system_error>

namespace Shalltear::CSharpEditor {

	namespace {

		namespace fs = std::filesystem;

		constexpr u64 MEGABYTE = 1024ull * 1024ull;
		constexpr std::string_view Base64Alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

		i32 HexValue(char c) {
			if (c >= '0' && c <= '9') {
				return c - '0';
			}
			if (c >= 'a' && c <= 'f') {
				return 10 + (c - 'a');
			}
			if (c >= 'A' && c <= 'F') {
				return 10 + (c - 'A');
			}
			return -1;
		}

		str HexToBase64(std::string_view hex) {
			if (hex.empty() || (hex.size() & 1u) != 0) {
				return {};
			}
			Vector<u8> raw{GetMemoryResource(MemTag::Editor)};
			raw.reserve(hex.size() / 2);
			for (size_t index = 0; index < hex.size(); index += 2) {
				const i32 hi = HexValue(hex[index]);
				const i32 lo = HexValue(hex[index + 1]);
				if (hi < 0 || lo < 0) {
					return {};
				}
				raw.push_back(static_cast<u8>((hi << 4) | lo));
			}
			str encoded;
			encoded.reserve(((raw.size() + 2) / 3) * 4);
			for (size_t index = 0; index < raw.size(); index += 3) {
				const u32 b0 = raw[index];
				const bool has1 = index + 1 < raw.size();
				const bool has2 = index + 2 < raw.size();
				const u32 b1 = has1 ? raw[index + 1] : 0;
				const u32 b2 = has2 ? raw[index + 2] : 0;
				const u32 triple = (b0 << 16) | (b1 << 8) | b2;
				encoded.push_back(Base64Alphabet[(triple >> 18) & 0x3Fu]);
				encoded.push_back(Base64Alphabet[(triple >> 12) & 0x3Fu]);
				encoded.push_back(has1 ? Base64Alphabet[(triple >> 6) & 0x3Fu] : '=');
				encoded.push_back(has2 ? Base64Alphabet[triple & 0x3Fu] : '=');
			}
			return encoded;
		}

		str EscapeJSON(std::string_view text) {
			str escaped;
			escaped.reserve(text.size());
			for (const char c : text) {
				if (c == '"' || c == '\\') {
					escaped.push_back('\\');
				}
				escaped.push_back(c);
			}
			return escaped;
		}

		bool WriteText(const fs::path& file, std::string_view text) {
			std::error_code ec;
			const fs::path target = MakeLongPath(file.generic_string());
			fs::create_directories(target.parent_path(), ec);
			std::ofstream stream(target, std::ios::binary | std::ios::trunc);
			stream.write(text.data(), static_cast<std::streamsize>(text.size()));
			stream.close();
			return static_cast<bool>(stream);
		}

		str ReadTrimmedText(const fs::path& file) {
			std::ifstream stream(MakeLongPath(file.generic_string()), std::ios::binary);
			if (!stream) {
				return {};
			}
			const str text((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
			return StringUtil::Trim(text);
		}

		bool ExtractAndStagePack(const str& archive, const str& staged, const DotNetToolchain::WebPack& pack, bool windowsHost,
								 const std::atomic<bool>* cancel, str& outError) {
			if (!ArchiveOps::ExtractZip(archive, staged, cancel, outError)) {
				return false;
			}
			const fs::path stagedPath(staged);
			const str expectedNuspec = pack.packageId + ".nuspec";
			std::error_code ec;
			// NuGet V3 fallback folders look up <lowercase-id>.nuspec on case-sensitive filesystems
			for (fs::directory_iterator it(MakeLongPath(staged), ec), end; !ec && it != end; it.increment(ec)) {
				std::error_code fileError;
				if (!it->is_regular_file(fileError) || it->path().extension() != ".nuspec") {
					continue;
				}
				const str actualName = it->path().filename().generic_string();
				if (actualName != expectedNuspec) {
					const fs::path temp = MakeLongPath((stagedPath / ".nuspec.tmp").generic_string());
					const fs::path finalPath = MakeLongPath((stagedPath / expectedNuspec).generic_string());
					fs::rename(it->path(), temp, fileError);
					if (!fileError) {
						fs::rename(temp, finalPath, fileError);
					}
					if (fileError) {
						outError = std::format("couldn't rename '{}' to '{}' ({})", actualName, expectedNuspec, fileError.message());
						return false;
					}
				}
				break;
			}
			if (!windowsHost) {
				const fs::path toolsDir = MakeLongPath((stagedPath / "tools").generic_string());
				ec.clear();
				if (fs::is_directory(toolsDir, ec)) {
					constexpr fs::perms EXEC_PERMS = fs::perms::owner_all | fs::perms::group_read | fs::perms::group_exec | fs::perms::others_read |
													 fs::perms::others_exec;
					for (fs::directory_iterator it(toolsDir, ec), end; !ec && it != end; it.increment(ec)) {
						std::error_code fileError;
						if (!it->is_regular_file(fileError)) {
							continue;
						}
						const str name = it->path().filename().generic_string();
						if (name == "ilc" || name.ends_with(".dylib") || name.ends_with(".so") || name.find(".so.") != str::npos) {
							fs::permissions(it->path(), EXEC_PERMS, fs::perm_options::replace, fileError);
							if (fileError) {
								outError = std::format("couldn't mark '{}' executable ({})", name, fileError.message());
								return false;
							}
						}
					}
				}
			}
			const str nupkgName = pack.packageId + "." + pack.version + ".nupkg";
			ec.clear();
			fs::copy_file(MakeLongPath(archive), MakeLongPath((stagedPath / nupkgName).generic_string()), fs::copy_options::overwrite_existing, ec);
			if (ec) {
				outError = std::format("couldn't copy '{}' into staged folder ({})", nupkgName, ec.message());
				return false;
			}
			const str contentHash = HexToBase64(pack.sha512);
			if (contentHash.empty()) {
				outError = std::format("invalid SHA-512 pin for '{}' ({})", pack.packageId, pack.version);
				return false;
			}
			if (!WriteText(stagedPath / (nupkgName + ".sha512"), contentHash)) {
				outError = std::format("couldn't write '{}.sha512'", nupkgName);
				return false;
			}
			const str metadata = std::format("{{\n  \"version\": 2,\n  \"contentHash\": \"{}\",\n  \"source\": \"{}\"\n}}\n", contentHash,
											 EscapeJSON(pack.source));
			if (!WriteText(stagedPath / ".nupkg.metadata", metadata)) {
				outError = "couldn't write '.nupkg.metadata'";
				return false;
			}
			ec.clear();
			if (!fs::is_regular_file(MakeLongPath((stagedPath / pack.probeFile).generic_string()), ec)) {
				outError = std::format("{} {} archive has no '{}' inside (layout changed?)", pack.packageId, pack.version, pack.probeFile);
				return false;
			}
			return true;
		}

	} // anonymous namespace

	WebAOTPackAcquire::WebAOTPackAcquire(WebPackAcquireOptions options) : _options(std::move(options)) {
		if (_options.curl.empty()) {
			_options.curl = FindSystemTool("curl");
		}
	}

	WebAOTPackAcquire::~WebAOTPackAcquire() {
		if (!IsFinished() && _status.step != WebPackStep::Idle) {
			Cancel();
		}
		Join();
	}

	bool WebAOTPackAcquire::CanAcquire(const DotNetToolchain::Pin& pin, const str& cacheRoot) {
		if (cacheRoot.empty()) {
			return false;
		}
		Vector<DotNetToolchain::WebPack> packs{GetMemoryResource(MemTag::Editor)};
		return DotNetToolchain::ResolveWebNativeAOTPacks(pin, packs);
	}

	bool WebAOTPackAcquire::IsPackStaged(const str& packagesRoot, const DotNetToolchain::WebPack& pack) {
		if (packagesRoot.empty()) {
			return false;
		}
		const str expectedHash = HexToBase64(pack.sha512);
		if (expectedHash.empty()) {
			return false;
		}
		const fs::path dir = fs::path(packagesRoot) / pack.packageId / pack.version;
		const str nupkgName = pack.packageId + "." + pack.version + ".nupkg";
		std::error_code ec;
		if (!fs::is_regular_file(MakeLongPath((dir / pack.probeFile).generic_string()), ec) ||
			!fs::is_regular_file(MakeLongPath((dir / nupkgName).generic_string()), ec) ||
			!fs::is_regular_file(MakeLongPath((dir / ".nupkg.metadata").generic_string()), ec)) {
			return false;
		}
		return ReadTrimmedText(dir / (nupkgName + ".sha512")) == expectedHash;
	}

	bool WebAOTPackAcquire::AreAllStaged(const str& packagesRoot, const DotNetToolchain::Pin& pin) {
		Vector<DotNetToolchain::WebPack> packs{GetMemoryResource(MemTag::Editor)};
		if (!DotNetToolchain::ResolveWebNativeAOTPacks(pin, packs)) {
			return false;
		}
		for (const DotNetToolchain::WebPack& pack : packs) {
			if (!IsPackStaged(packagesRoot, pack)) {
				return false;
			}
		}
		return true;
	}

	bool WebAOTPackAcquire::IsFinished() const {
		return _status.step == WebPackStep::Done || _status.step == WebPackStep::Failed || _status.step == WebPackStep::Cancelled;
	}

	void WebAOTPackAcquire::Join() {
		if (_worker.joinable()) {
			_worker.join();
		}
	}

	void WebAOTPackAcquire::RemoveWork() {
		if (!_work.empty()) {
			std::error_code ec;
			fs::remove_all(MakeLongPath(_work), ec);
		}
	}

	str WebAOTPackAcquire::TakeLastLine() {
		_child.DrainLines(_lines);
		str last;
		for (const str& line : _lines) {
			if (!line.empty()) {
				last = line;
			}
		}
		_lines.clear();
		return last;
	}

	void WebAOTPackAcquire::Fail(str message) {
		_child.Kill();
		_cancel = true;
		Join();
		RemoveWork();
		_status.error = std::move(message);
		_status.step = WebPackStep::Failed;
	}

	void WebAOTPackAcquire::Start() {
		if (_status.step != WebPackStep::Idle) {
			return;
		}
		_status = {};
		_cancel = false;
		_missing.clear();

		Vector<DotNetToolchain::WebPack> all{GetMemoryResource(MemTag::Editor)};
		if (!DotNetToolchain::ResolveWebNativeAOTPacks(_options.pin, all)) {
			Fail("WebAssembly NativeAOT-LLVM package pin is incomplete");
			return;
		}
		if (_options.packagesRoot.empty()) {
			Fail("no user data folder to download WebAssembly NativeAOT-LLVM packages into");
			return;
		}
		for (const DotNetToolchain::WebPack& pack : all) {
			if (!IsPackStaged(_options.packagesRoot, pack)) {
				_missing.push_back(pack);
			}
		}
		_status.count = static_cast<u32>(_missing.size());
		if (_missing.empty()) {
			_status.step = WebPackStep::Done;
			return;
		}
		std::error_code ec;
		fs::create_directories(MakeLongPath(_options.packagesRoot), ec);
		if (ec) {
			Fail(std::format("couldn't create '{}' ({})", _options.packagesRoot, ec.message()));
			return;
		}
		_work = (fs::path(_options.packagesRoot) / ".web-aot.partial").generic_string();
		_status.index = 0;
		BeginPack();
	}

	void WebAOTPackAcquire::BeginPack() {
		if (_status.index >= _missing.size()) {
			RemoveWork();
			_status.step = WebPackStep::Done;
			return;
		}
		_downloadRetried = false;
		_status.packageId = Current().packageId;
		_status.version = Current().version;
		RemoveWork();
		_staged = (fs::path(_work) / "staged").generic_string();
		_archive = (fs::path(_work) / (Current().packageId + "." + Current().version + ".nupkg")).generic_string();
		std::error_code ec;
		fs::create_directories(MakeLongPath(_staged), ec);
		if (ec) {
			Fail(std::format("couldn't create '{}' ({})", _staged, ec.message()));
			return;
		}
		BeginDownload();
	}

	void WebAOTPackAcquire::BeginDownload() {
		_status.step = WebPackStep::Downloading;
		_status.bytesDone = 0;
		const str command = std::format("{} --silent --show-error --location --fail --output {} {}", QuoteCommandArgument(_options.curl),
										QuoteCommandArgument(_archive), QuoteCommandArgument(Current().url));
		if (_options.curl.empty() || !_child.Start(command, _work)) {
			Fail(std::format("curl was not found. Download {} manually into '{}'", Current().url, _options.packagesRoot));
		}
	}

	bool WebAOTPackAcquire::RetryDownload() {
		if (_downloadRetried) {
			return false;
		}
		_downloadRetried = true;
		++_status.retries;
		std::error_code ec;
		fs::remove(MakeLongPath(_archive), ec);
		BeginDownload();
		return true;
	}

	void WebAOTPackAcquire::BeginVerify() {
		_status.step = WebPackStep::Verifying;
		_workerDone = false;
		_workerResult.clear();
		const str archive = _archive;
		_worker = std::thread([this, archive] {
			_workerResult = HashFile(archive);
			_workerDone = true;
		});
	}

	void WebAOTPackAcquire::BeginExtract() {
		_status.step = WebPackStep::Extracting;
		_workerDone = false;
		_workerOk = false;
		_workerResult.clear();
		const str archive = _archive;
		const str staged = _staged;
		const DotNetToolchain::WebPack pack = Current();
		const bool windowsHost = _options.pin.hostRid.starts_with("win");
		_worker = std::thread([this, archive, staged, pack, windowsHost] {
			str error;
			_workerOk = ExtractAndStagePack(archive, staged, pack, windowsHost, &_cancel, error);
			_workerResult = std::move(error);
			_workerDone = true;
		});
	}

	void WebAOTPackAcquire::FinishPack() {
		const fs::path dest = fs::path(_options.packagesRoot) / Current().packageId / Current().version;
		const fs::path destLong = MakeLongPath(dest.generic_string());
		std::error_code ec;
		fs::remove_all(destLong, ec);
		ec.clear();
		fs::create_directories(destLong.parent_path(), ec);
		if (ec) {
			Fail(std::format("couldn't create '{}' ({})", dest.parent_path().generic_string(), ec.message()));
			return;
		}
		fs::rename(MakeLongPath(_staged), destLong, ec);
		if (ec) {
			Fail(std::format("couldn't move {} {} into '{}' ({})", Current().packageId, Current().version, dest.generic_string(), ec.message()));
			return;
		}
		RemoveWork();
		++_status.index;
		BeginPack();
	}

	void WebAOTPackAcquire::Pump() {
		i32 exitCode = 0;
		switch (_status.step) {
		case WebPackStep::Downloading: {
			std::error_code ec;
			const std::uintmax_t size = fs::file_size(MakeLongPath(_archive), ec);
			_status.bytesDone = ec ? _status.bytesDone : static_cast<u64>(size);
			if (!_child.TryFinish(exitCode)) {
				return;
			}
			const str detail = TakeLastLine();
			if (exitCode != 0) {
				if (!RetryDownload()) {
					Fail(std::format("{} {} download failed ({}). Check the connection, then try again", Current().packageId, Current().version,
									 detail.empty() ? std::format("curl exit {}", exitCode) : detail));
				}
				return;
			}
			BeginVerify();
			return;
		}
		case WebPackStep::Verifying:
			if (!_workerDone) {
				return;
			}
			Join();
			if (_workerResult != Current().sha512) {
				if (!RetryDownload()) {
					Fail(std::format("{} {} archive has SHA-512 {}, expected {}. Try again", Current().packageId, Current().version,
									 _workerResult.empty() ? str("(unreadable)") : _workerResult, Current().sha512));
				}
				return;
			}
			BeginExtract();
			return;
		case WebPackStep::Extracting:
			if (!_workerDone) {
				return;
			}
			Join();
			if (!_workerOk) {
				Fail(std::format("{} {} archive couldn't be extracted ({})", Current().packageId, Current().version, _workerResult));
				return;
			}
			FinishPack();
			return;
		default:
			return;
		}
	}

	void WebAOTPackAcquire::Cancel() {
		if (IsFinished() || _status.step == WebPackStep::Idle) {
			return;
		}
		_cancel = true;
		_child.Kill();
		Join();
		RemoveWork();
		_status.step = WebPackStep::Cancelled;
	}

	bool WebAOTPackAcquire::Run() {
		Start();
		while (!IsFinished()) {
			Pump();
			if (!IsFinished()) {
				std::this_thread::sleep_for(std::chrono::milliseconds(5));
			}
		}
		return _status.step == WebPackStep::Done;
	}

	str WebAOTPackAcquire::DescribeStep() const {
		switch (_status.step) {
		case WebPackStep::Downloading:
			return std::format("Downloading {} {} ({} MB, {} of {})", _status.packageId, _status.version, _status.bytesDone / MEGABYTE,
							   _status.index + 1, _status.count);
		case WebPackStep::Verifying:
			return std::format("Checking {} {} ({} of {})", _status.packageId, _status.version, _status.index + 1, _status.count);
		case WebPackStep::Extracting:
			return std::format("Extracting {} {} ({} of {})", _status.packageId, _status.version, _status.index + 1, _status.count);
		case WebPackStep::Done:
			return "WebAssembly NativeAOT-LLVM packages are ready";
		case WebPackStep::Failed:
			return _status.error;
		case WebPackStep::Cancelled:
			return "WebAssembly NativeAOT-LLVM package download cancelled";
		default:
			return {};
		}
	}

} // namespace Shalltear::CSharpEditor
