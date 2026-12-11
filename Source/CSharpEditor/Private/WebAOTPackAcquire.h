#pragma once

#include "DotNetToolchain.h"

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/Editor/ChildProcess.h"

#include <atomic>
#include <thread>

namespace Shalltear::CSharpEditor {

	enum class WebPackStep : u8 {
		Idle = 0,
		Downloading,
		Verifying,
		Extracting,
		Done,
		Failed,
		Cancelled
	};

	struct WebPackAcquireOptions {
		DotNetToolchain::Pin pin;
		str packagesRoot;
		str curl;
	};

	struct WebPackAcquireStatus {
		WebPackStep step = WebPackStep::Idle;
		u32 index = 0;
		u32 count = 0;
		u64 bytesDone = 0;
		u32 retries = 0;
		str packageId;
		str version;
		str error;
	};

	class WebAOTPackAcquire {
	public:
		explicit WebAOTPackAcquire(WebPackAcquireOptions options);
		~WebAOTPackAcquire();

		WebAOTPackAcquire(const WebAOTPackAcquire&) = delete;
		WebAOTPackAcquire& operator=(const WebAOTPackAcquire&) = delete;

		static bool CanAcquire(const DotNetToolchain::Pin& pin, const str& cacheRoot);
		static bool IsPackStaged(const str& packagesRoot, const DotNetToolchain::WebPack& pack);
		static bool AreAllStaged(const str& packagesRoot, const DotNetToolchain::Pin& pin);

		void Start();
		void Pump();
		void Cancel();
		bool Run();

		const WebPackAcquireStatus& GetStatus() const { return _status; }
		bool IsFinished() const;
		str DescribeStep() const;
	private:
		const DotNetToolchain::WebPack& Current() const { return _missing[_status.index]; }
		void BeginPack();
		void BeginDownload();
		void BeginVerify();
		void BeginExtract();
		bool RetryDownload();
		void FinishPack();
		void Fail(str message);
		void Join();
		void RemoveWork();
		str TakeLastLine();

		WebPackAcquireOptions _options;
		WebPackAcquireStatus _status;
		Vector<DotNetToolchain::WebPack> _missing{GetMemoryResource(MemTag::Editor)};
		ChildProcess _child;
		std::thread _worker;
		std::atomic<bool> _workerDone{false};
		std::atomic<bool> _cancel{false};
		bool _workerOk = false;
		str _workerResult;
		Vector<str> _lines{GetMemoryResource(MemTag::Editor)};
		str _work;
		str _archive;
		str _staged;
		bool _downloadRetried = false;
	};

} // namespace Shalltear::CSharpEditor
