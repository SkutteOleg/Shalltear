#include "ToolArchives.h"

#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/StringUtil.h"

#include "Shalltear/Editor/ArchiveOps.h"

#include "Checksums.h"
#include "Platform/EditorPlatform.h"
#include "ZipWriter.h"

#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <system_error>

namespace Shalltear::ToolArchives {

	namespace {

		namespace fs = std::filesystem;

		constexpr u64 MEGABYTE = 1000ull * 1000ull;

		void RemoveTree(const str& path) {
			std::error_code ec;
			if (!path.empty()) {
				fs::remove_all(fs::path{path}, ec);
			}
		}

		bool WriteText(const str& path, std::string_view text) {
			std::error_code ec;
			fs::create_directories(fs::path{path}.parent_path(), ec);
			std::ofstream stream(fs::path{path}, std::ios::binary | std::ios::trunc);
			stream.write(text.data(), static_cast<std::streamsize>(text.size()));
			return static_cast<bool>(stream);
		}

	} // anonymous namespace

	str FileNameOf(const str& url) {
		const size_t slash = url.find_last_of('/');
		return StringUtil::Replace(slash == str::npos ? url : url.substr(slash + 1), "%2B", "+");
	}

	str BelowTop(std::string_view name) {
		const size_t slash = name.find('/');
		return slash == std::string_view::npos ? str() : str(name.substr(slash + 1));
	}

	bool ExtractZip(const str& archive, const str& target, const WantedFn& wanted, const std::atomic<bool>* cancel, u32& extracted, str& error) {
		extracted = 0;
		ZipReader reader;
		if (!reader.Open(archive, error)) {
			return false;
		}
		const bool posixHost = EditorPlatform::GetHostPlatformName() != "Windows";
		Vector<u8> bytes{GetMemoryResource(MemTag::Editor)};
		for (const ZipEntryInfo& entry : reader.GetEntries()) {
			if (cancel && cancel->load()) {
				error = "cancelled";
				return false;
			}
			if (entry.name.empty() || entry.name.back() == '/') {
				continue;
			}
			const str relative = wanted ? wanted(entry.name) : entry.name;
			if (relative.empty()) {
				continue;
			}
			if (relative.find("..") != str::npos || fs::path(relative).is_absolute()) {
				error = std::format("'{}' in '{}' points outside its folder", entry.name, archive);
				return false;
			}
			if (!reader.Read(entry, bytes, error)) {
				return false;
			}
			const fs::path out = fs::path(target) / relative;
			std::error_code ec;
			fs::create_directories(out.parent_path(), ec);
			if (ec) {
				error = std::format("couldn't create '{}' ({})", out.parent_path().generic_string(), ec.message());
				return false;
			}
			const u32 mode = ZipReader::GetUnixMode(entry);
			constexpr u32 LINK_TYPE = 0120000;
			constexpr u32 TYPE_MASK = 0170000;
			if ((mode & TYPE_MASK) == LINK_TYPE) {
				if (!posixHost) {
					error = std::format("'{}' in '{}' is a symbolic link (layout changed?)", entry.name, archive);
					return false;
				}
				fs::remove(out, ec);
				fs::create_symlink(fs::path(str(bytes.begin(), bytes.end())), out, ec);
				if (ec) {
					error = std::format("couldn't link '{}' ({})", out.generic_string(), ec.message());
					return false;
				}
				++extracted;
				continue;
			}
			std::ofstream stream(out, std::ios::binary | std::ios::trunc);
			stream.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
			stream.close();
			if (!stream) {
				error = std::format("couldn't write '{}'", out.generic_string());
				return false;
			}
			if (posixHost && (mode & 0777) != 0) {
				fs::permissions(out, static_cast<fs::perms>(mode & 0777), fs::perm_options::replace, ec);
			}
			++extracted;
		}
		return true;
	}

	Acquire::Acquire(Options options)
		: _options(std::move(options)) {
		if (_options.curl.empty()) {
			_options.curl = EditorPlatform::FindSystemTool("curl");
		}
		if (_options.tar.empty()) {
			_options.tar = EditorPlatform::FindSystemTool("tar");
		}
		_status.count = static_cast<u32>(_options.items.size());
	}

	Acquire::~Acquire() {
		if (!IsFinished() && _status.step != Step::Idle) {
			Cancel();
		}
		Join();
	}

	bool Acquire::IsFinished() const {
		return _status.step == Step::Done || _status.step == Step::Failed || _status.step == Step::Cancelled;
	}

	void Acquire::Join() {
		if (_worker.joinable()) {
			_worker.join();
		}
	}

	const Archive& Acquire::CurrentArchive() const {
		return _file < 0 ? Current().archive : Current().files[static_cast<size_t>(_file)].archive;
	}

	void Acquire::Fail(str message) {
		_child.Kill();
		_cancel = true;
		Join();
		RemoveTree(_work);
		_status.error = std::move(message);
		_status.step = Step::Failed;
	}

	void Acquire::Start() {
		if (_status.step != Step::Idle) {
			return;
		}
		std::error_code ec;
		fs::create_directories(fs::path{_options.workRoot}, ec);
		if (ec) {
			Fail(std::format("couldn't create '{}' ({})", _options.workRoot, ec.message()));
			return;
		}
		_status.index = 0;
		BeginItem();
	}

	void Acquire::BeginItem() {
		if (_status.index >= _options.items.size()) {
			str error;
			if (_options.done && !_options.done(error)) {
				Fail(error);
				return;
			}
			_status.step = Step::Done;
			return;
		}
		_file = -1;
		_retried = false;
		_extractRetried = false;
		_work = std::format("{}/{}.partial", _options.workRoot, StringUtil::Replace(Current().name, " ", "-"));
		RemoveTree(_work);
		std::error_code ec;
		fs::create_directories(fs::path{_work} / "staged", ec);
		_archive = _work + "/" + FileNameOf(Current().archive.url);
		_staged = _work + "/staged";
		_source.clear();
		BeginDownload();
	}

	void Acquire::BeginDownload() {
		_status.step = Step::Downloading;
		_status.bytesDone = 0;
		_status.bytesTotal = CurrentArchive().size;
		const str command = std::format("{} --silent --show-error --location --fail --output {} {}", QuoteCommandArgument(_options.curl),
										QuoteCommandArgument(_archive), QuoteCommandArgument(CurrentArchive().url));
		if (_options.curl.empty() || !_child.Start(command, _work)) {
			Fail(std::format("curl was not found. Download {} manually into '{}'", CurrentArchive().url, Current().folder));
		}
	}

	bool Acquire::Retry() {
		if (_retried) {
			return false;
		}
		_retried = true;
		++_status.retries;
		std::error_code ec;
		fs::remove(fs::path{_archive}, ec);
		if (_file < 0) {
			RemoveTree(_staged);
			fs::create_directories(fs::path{_staged}, ec);
		}
		BeginDownload();
		return true;
	}

	bool Acquire::RetryExtract() {
		if (_extractRetried || _cancel) {
			return false;
		}
		_extractRetried = true;
		++_status.retries;
		RemoveTree(_staged);
		std::error_code ec;
		fs::create_directories(fs::path{_staged}, ec);
		BeginExtract();
		return true;
	}

	void Acquire::BeginVerify() {
		_status.step = Step::Verifying;
		_workerDone = false;
		_worker = std::thread([this] {
			_workerResult = Checksums::HashFileSHA256(_archive);
			_workerDone = true;
		});
	}

	void Acquire::BeginExtract() {
		_status.step = Step::Extracting;
		const Item& item = Current();
		if (item.unpack == Unpack::Tar) {
			str command = std::format("{} -xf {} -C {}", QuoteCommandArgument(_options.tar), QuoteCommandArgument(_archive), QuoteCommandArgument(_staged));
			for (const str& member : item.members) {
				command += " " + QuoteCommandArgument(member);
			}
			if (_options.tar.empty() || !_child.Start(command, _work)) {
				Fail(std::format("tar was not found. Extract '{}' into '{}'", _archive, item.folder));
			}
			return;
		}
		_workerDone = false;
		_workerOk = false;
		_worker = std::thread([this, &item] {
			if (item.unpack == Unpack::Copy) {
				std::error_code ec;
				fs::copy_file(fs::path{_archive}, fs::path{_staged} / FileNameOf(item.archive.url), fs::copy_options::overwrite_existing, ec);
				_workerOk = !ec;
				_workerResult = ec ? ec.message() : str();
			} else {
				u32 extracted = 0;
				str error;
				_workerOk = ExtractZip(_archive, _staged, item.wanted, &_cancel, extracted, error) && extracted > 0;
				_workerResult = _workerOk ? str() : (error.empty() ? str("nothing to extract (layout changed?)") : error);
			}
			_workerDone = true;
		});
	}

	void Acquire::BeginFile() {
		_retried = false;
		_archive = std::format("{}/file-{}-{}", _work, _file, FileNameOf(CurrentArchive().url));
		BeginDownload();
	}

	void Acquire::PlaceFile() {
		const File& file = Current().files[static_cast<size_t>(_file)];
		std::error_code ec;
		fs::copy_file(fs::path{_archive}, fs::path{_source} / file.name, fs::copy_options::overwrite_existing, ec);
		if (ec) {
			Fail(std::format("couldn't copy {} into '{}' ({})", file.name, _source, ec.message()));
			return;
		}
		if (static_cast<size_t>(++_file) < Current().files.size()) {
			BeginFile();
			return;
		}
		FinishItem();
	}

	void Acquire::FinishItem() {
		const Item& item = Current();
		const str target = item.folder;
		RemoveTree(target);
		std::error_code ec;
		fs::create_directories(fs::path{target}.parent_path(), ec);
		fs::rename(fs::path{_source}, fs::path{target}, ec);
		if (ec) {
			Fail(std::format("couldn't move {} into '{}' ({})", item.name, target, ec.message()));
			return;
		}
		if (item.present && !item.present(target)) {
			RemoveTree(target);
			Fail(std::format("the {} archive has no {} {} inside (layout changed?)", item.name, item.name, item.version));
			return;
		}
		str error;
		if (item.installed && !item.installed(target, error)) {
			RemoveTree(target);
			Fail(error);
			return;
		}
		WriteText(target + "/.fetched", item.version + "\n");
		RemoveTree(_work);
		++_status.index;
		BeginItem();
	}

	void Acquire::Pump() {
		i32 exitCode = 0;
		switch (_status.step) {
		case Step::Downloading: {
			std::error_code ec;
			const std::uintmax_t size = fs::file_size(fs::path{_archive}, ec);
			_status.bytesDone = ec ? _status.bytesDone : static_cast<u64>(size);
			if (!_child.TryFinish(exitCode)) {
				return;
			}
			Vector<str> lines{GetMemoryResource(MemTag::Editor)};
			_child.DrainLines(lines);
			if (exitCode != 0 && !Retry()) {
				Fail(std::format("{} download failed ({}). Check the connection, then try again", Current().name,
								 lines.empty() ? std::format("curl exit {}", exitCode) : lines.back()));
			} else if (exitCode == 0) {
				BeginVerify();
			}
			return;
		}
		case Step::Verifying:
			if (!_workerDone) {
				return;
			}
			Join();
			if (_workerResult != CurrentArchive().sha256) {
				if (!Retry()) {
					Fail(std::format("{} archive has SHA-256 {}, expected {}. Try again", Current().name,
									 _workerResult.empty() ? str("(unreadable)") : _workerResult, CurrentArchive().sha256));
				}
				return;
			}
			if (_file >= 0) {
				PlaceFile();
				return;
			}
			BeginExtract();
			return;
		case Step::Extracting: {
			bool extracted = false;
			if (Current().unpack == Unpack::Tar) {
				if (!_child.TryFinish(exitCode)) {
					return;
				}
				if (exitCode != 0 && !RetryExtract()) {
					Fail(std::format("the {} archive couldn't be extracted (tar exit {})", Current().name, exitCode));
				}
				extracted = exitCode == 0;
			} else {
				if (!_workerDone) {
					return;
				}
				Join();
				if (!_workerOk && !RetryExtract()) {
					Fail(std::format("{} archive couldn't be extracted ({})", Current().name, _workerResult));
				}
				extracted = _workerOk;
			}
			if (!extracted) {
				return;
			}
			const str& subfolder = Current().subfolder;
			if (Current().firstSubfolder) {
				_source = _staged;
				std::error_code ec;
				for (fs::directory_iterator it(fs::path{_staged}, ec), end; !ec && it != end; it.increment(ec)) {
					if (it->is_directory(ec)) {
						_source = it->path().generic_string();
						break;
					}
				}
				if (!subfolder.empty()) {
					const str nested = _source + "/" + subfolder;
					if (fs::is_directory(fs::path{nested}, ec)) {
						_source = nested;
					}
				}
			} else {
				_source = subfolder.empty() ? _staged : _staged + "/" + subfolder;
			}
			if (!Current().files.empty()) {
				_file = 0;
				BeginFile();
				return;
			}
			FinishItem();
			return;
		}
		default:
			return;
		}
	}

	void Acquire::Cancel() {
		if (IsFinished() || _status.step == Step::Idle) {
			return;
		}
		_cancel = true;
		_child.Kill();
		Join();
		RemoveTree(_work);
		_status.step = Step::Cancelled;
	}

	bool Acquire::Run() {
		Start();
		while (!IsFinished()) {
			Pump();
			if (!IsFinished()) {
				std::this_thread::sleep_for(std::chrono::milliseconds(5));
			}
		}
		return _status.step == Step::Done;
	}

	str Acquire::DescribeStep() const {
		const bool inItem = _status.index < _options.items.size();
		const str name = inItem ? Current().name : str();
		const str version = inItem ? Current().version : str();
		switch (_status.step) {
		case Step::Downloading:
			return std::format("Downloading {} {} ({} of {} MB, {} of {})", name, version, _status.bytesDone / MEGABYTE, _status.bytesTotal / MEGABYTE,
							   _status.index + 1, _status.count);
		case Step::Verifying:
			return std::format("Checking {} {}", name, version);
		case Step::Extracting:
			return std::format("Extracting {} {}", name, version);
		case Step::Done:
			return _options.doneText;
		case Step::Failed:
			return _status.error;
		case Step::Cancelled:
			return "Download cancelled";
		default:
			return {};
		}
	}

} // namespace Shalltear::ToolArchives

namespace Shalltear::ArchiveOps {

	bool ExtractZip(const str& archive, const str& target, const std::atomic<bool>* cancel, str& outError) {
		u32 extracted = 0;
		if (!ToolArchives::ExtractZip(archive, target, {}, cancel, extracted, outError)) {
			return false;
		}
		if (extracted == 0) {
			outError = std::format("'{}' has no files to extract", archive);
			return false;
		}
		return true;
	}

} // namespace Shalltear::ArchiveOps
