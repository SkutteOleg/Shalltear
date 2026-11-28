#include "Platform/Android/AndroidBridge.h"

#include <atomic>
#include <chrono>

namespace Shalltear::Android {

	namespace {

		std::atomic<void*> _javaVM{nullptr};
		std::atomic<void*> _assetManager{nullptr};
		std::atomic<void*> _classLoader{nullptr};

		// a desktop main thread's size (bionic's default is 1 MB)
		constexpr size_t GAME_STACK_BYTES = 8u << 20;

	} // anonymous namespace

	void EventQueue::Post(const Record& record) {
		{
			std::lock_guard<std::mutex> lock(_mutex);
			Record stamped = record;
			stamped.sequence = _nextSequence++;
			stamped.awaited = false;
			_records.push_back(stamped);
		}
		_posted.notify_all();
	}

	void EventQueue::PostAndWait(const Record& record) {
		std::unique_lock<std::mutex> lock(_mutex);
		if (_closed) {
			return;
		}
		Record stamped = record;
		stamped.sequence = _nextSequence++;
		stamped.awaited = true;
		const u64 sequence = stamped.sequence;
		_records.push_back(stamped);
		_posted.notify_all();
		_acknowledged.wait(lock, [&] { return _closed || _lastAcknowledged >= sequence; });
	}

	size_t EventQueue::Drain(std::vector<Record>& out) {
		std::lock_guard<std::mutex> lock(_mutex);
		const size_t count = _records.size();
		out.insert(out.end(), _records.begin(), _records.end());
		_records.clear();
		return count;
	}

	bool EventQueue::Wait(f64 timeoutSeconds) {
		std::unique_lock<std::mutex> lock(_mutex);
		if (_records.empty() && timeoutSeconds > 0.0) {
			_posted.wait_for(lock, std::chrono::duration<f64>(timeoutSeconds), [&] { return !_records.empty(); });
		}
		return !_records.empty();
	}

	void EventQueue::Acknowledge(u64 sequence) {
		{
			std::lock_guard<std::mutex> lock(_mutex);
			if (sequence > _lastAcknowledged) {
				_lastAcknowledged = sequence;
			}
		}
		_acknowledged.notify_all();
	}

	void EventQueue::Close() {
		{
			std::lock_guard<std::mutex> lock(_mutex);
			_closed = true;
		}
		_acknowledged.notify_all();
		_posted.notify_all();
	}

	Bridge::~Bridge() {
		if (_joinable) {
			::pthread_join(_game, nullptr);
		}
	}

	bool Bridge::Start(StartInfo&& info, GameEntry entry) {
		void* replaced = nullptr;
		bool start = false;
		{
			std::lock_guard<std::mutex> lock(_mutex);
			replaced = _activity;
			_activity = info.activity;
			if (!_started) {
				_started = true;
				_running = true;
				_entry = entry;
				_arguments = std::move(info.arguments);
				start = true;
			}
		}
		if (replaced) {
			Record record;
			record.kind = RecordKind::ActivityReplaced;
			record.pointer = replaced;
			_queue.Post(record);
		}
		if (start) {
			pthread_attr_t attributes;
			::pthread_attr_init(&attributes);
			::pthread_attr_setstacksize(&attributes, GAME_STACK_BYTES);
			_joinable = ::pthread_create(&_game, &attributes, &Bridge::RunGame, this) == 0;
			::pthread_attr_destroy(&attributes);
		}
		return start;
	}

	bool Bridge::IsGameRunning() const {
		std::lock_guard<std::mutex> lock(_mutex);
		return _running;
	}

	bool Bridge::HasGameStarted() const {
		std::lock_guard<std::mutex> lock(_mutex);
		return _started;
	}

	void* Bridge::GetActivity() const {
		std::lock_guard<std::mutex> lock(_mutex);
		return _activity;
	}

	void Bridge::SetHooks(const JavaHooks& hooks) {
		_hooks = hooks;
	}

	void* Bridge::RunGame(void* bridge) {
		Bridge& self = *static_cast<Bridge*>(bridge);
		if (self._hooks.attachThread) {
			self._hooks.attachThread();
		}
		std::vector<char*> argv;
		for (str& argument : self._arguments) {
			argv.push_back(argument.data());
		}
		argv.push_back(nullptr);
		const int code = self._entry(static_cast<int>(self._arguments.size()), argv.data());
		{
			std::lock_guard<std::mutex> lock(self._mutex);
			self._running = false;
		}
		self._queue.Close();
		if (self._hooks.gameExited) {
			self._hooks.gameExited(code);
		}
		return nullptr;
	}

	Bridge& GetBridge() {
		// game thread may outlive static destruction
		[[clang::no_destroy]] static Bridge bridge;
		return bridge;
	}

	void SetVM(void* javaVM) {
		_javaVM.store(javaVM);
	}

	void* GetVM() {
		return _javaVM.load();
	}

	void SetAssetManager(void* assetManager) {
		_assetManager.store(assetManager);
	}

	void* GetAssetManager() {
		return _assetManager.load();
	}

	void SetClassLoader(void* classLoader) {
		_classLoader.store(classLoader);
	}

	void* GetClassLoader() {
		return _classLoader.load();
	}

} // namespace Shalltear::Android
