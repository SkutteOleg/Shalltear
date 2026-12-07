#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/Editor/ChildProcess.h"
#include "Shalltear/Editor/EditorAPI.h"

#include <atomic>
#include <functional>
#include <string_view>
#include <thread>

namespace Shalltear::ToolArchives {

	struct Archive {
		str url;
		u64 size = 0;
		str sha256;
	};

	// zip entry name -> path under target (empty to skip)
	using WantedFn = std::function<str(std::string_view name)>;

	enum class Unpack : u8 {
		Zip,
		Tar,
		Copy
	};

	struct File {
		Archive archive;
		str name;
	};

	struct Item {
		str name;
		str version;
		Archive archive;
		Unpack unpack = Unpack::Zip;
		WantedFn wanted;
		Vector<str> members;
		str subfolder;
		bool firstSubfolder = false;
		Vector<File> files;
		str folder;
		std::function<bool(const str& folder)> present;
		std::function<bool(const str& folder, str& error)> installed;
	};

	enum class Step : u8 {
		Idle,
		Downloading,
		Verifying,
		Extracting,
		Done,
		Failed,
		Cancelled
	};

	struct Options {
		str workRoot;
		str curl;
		str tar;
		Vector<Item> items;
		str doneText;
		std::function<bool(str& error)> done;
	};

	struct Status {
		Step step = Step::Idle;
		u32 index = 0;
		u32 count = 0;
		u64 bytesDone = 0;
		u64 bytesTotal = 0;
		u32 retries = 0;
		str error;
	};

	SHALLTEAR_EDITOR_API str FileNameOf(const str& url);

	SHALLTEAR_EDITOR_API str BelowTop(std::string_view name);

	SHALLTEAR_EDITOR_API bool ExtractZip(const str& archive, const str& target, const WantedFn& wanted, const std::atomic<bool>* cancel, u32& extracted,
										 str& error);

	class SHALLTEAR_EDITOR_API Acquire {
	public:
		explicit Acquire(Options options);
		~Acquire();

		Acquire(const Acquire&) = delete;
		Acquire& operator=(const Acquire&) = delete;

		void Start();
		void Pump();
		void Cancel();
		bool Run();

		const Status& GetStatus() const { return _status; }
		bool IsFinished() const;
		str DescribeStep() const;
	private:
		const Item& Current() const { return _options.items[_status.index]; }
		const Archive& CurrentArchive() const;
		void BeginItem();
		void BeginDownload();
		void BeginVerify();
		void BeginExtract();
		void BeginFile();
		void PlaceFile();
		void FinishItem();
		bool Retry();
		bool RetryExtract();
		void Fail(str message);
		void Join();

		Options _options;
		Status _status;
		ChildProcess _child;
		std::thread _worker;
		std::atomic<bool> _workerDone{false};
		std::atomic<bool> _cancel{false};
		bool _workerOk = false;
		str _workerResult;
		str _work;
		str _archive;
		str _staged;
		str _source;
		i32 _file = -1;
		bool _retried = false;
		bool _extractRetried = false;
	};

} // namespace Shalltear::ToolArchives
