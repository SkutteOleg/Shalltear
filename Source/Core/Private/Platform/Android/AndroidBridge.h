#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Input/TextInput.h"
#include "Shalltear/Core/Types.h"

#include <condition_variable>
#include <deque>
#include <mutex>
#include <vector>

#include <pthread.h>

namespace Shalltear::Android {

	// must match PlayerBridge.java's constants
	enum class RecordKind : u8 {
		None = 0,
		Start = 1,
		Resume = 2,
		Pause = 3,
		Stop = 4,
		Destroy = 5,
		Focus = 6,
		TrimMemory = 7,
		Configuration = 8,
		Back = 9,
		SurfaceCreated = 10,
		SurfaceChanged = 11,
		SurfaceDestroyed = 12,
		ActivityReplaced = 13,
		Touch = 14,
		Key = 15,
		Mouse = 16,
		GamepadAdded = 17,
		GamepadRemoved = 18,
		GamepadKey = 19,
		GamepadAxes = 20,
		TextState = 21,
		TextSubmit = 22,
		Insets = 23,
		PermissionAnswered = 24,
	};

	// must match PlayerBridge.java's constants
	enum class TouchAction : i32 {
		Down = 0,
		Move = 1,
		Up = 2,
		Cancel = 3,
	};

	// must match PlayerBridge.java's constants
	enum class MouseAction : i32 {
		Move = 0,
		Press = 1,
		Release = 2,
		Scroll = 3,
		Relative = 4,
	};

	inline constexpr size_t RECORD_AXES = 8;

	struct InputRecord {
		i32 action = 0;
		// pointer id, key code or MotionEvent button bit
		i32 code = 0;
		i32 device = 0;
		i32 scanCode = 0;
		i32 metaState = 0;
		i32 repeat = 0;
		i32 character = 0;
		bool down = false;
		// x/y 1st, then pressure or scroll x/y
		f32 axes[RECORD_AXES] = {};
	};

	struct Record {
		RecordKind kind = RecordKind::None;
		i32 value = 0;
		i32 width = 0;
		i32 height = 0;
		// acquired ANativeWindow*/replaced activity's global reference/payload
		void* pointer = nullptr;
		u64 sequence = 0;
		bool awaited = false;
		InputRecord input;
	};

	// offsets in code points, freed by game thread
	struct TextStateRecord {
		TextInputState state;
		u64 stamp = 0;
	};

	// freed by game thread
	struct PermissionRecord {
		str name;
		bool granted = false;
	};

	class EventQueue {
	public:
		void Post(const Record& record);
		// blocks until game thread acknowledges (or has exited)
		void PostAndWait(const Record& record);
		size_t Drain(std::vector<Record>& out);
		bool Wait(f64 timeoutSeconds);
		void Acknowledge(u64 sequence);
		void Close();
	private:
		std::mutex _mutex;
		std::condition_variable _posted;
		std::condition_variable _acknowledged;
		std::deque<Record> _records;
		u64 _nextSequence = 1;
		u64 _lastAcknowledged = 0;
		bool _closed = false;
	};

	struct JavaHooks {
		void (*attachThread)() = nullptr;
		// game thread's last call (thread detached)
		void (*gameExited)(int code) = nullptr;
		void (*finishActivity)() = nullptr;
		void (*releaseReference)(void* globalReference) = nullptr;
		f32 (*refreshRate)() = nullptr;
		bool (*setClipboardText)(std::string_view text) = nullptr;
		str (*clipboardText)() = nullptr;
		void (*capturePointer)(bool captured) = nullptr;
		// UTF-16 offsets, count stamped on each state posted back
		void (*textBegin)(i32 kind, bool multiline, std::string_view text, i32 selectionStart, i32 selectionEnd, u64 count) = nullptr;
		void (*textSetState)(std::string_view text, i32 selectionStart, i32 selectionEnd, u64 count) = nullptr;
		void (*textEnd)() = nullptr;
		i32 (*orientation)() = nullptr;
		void (*setOrientation)(i32 orientation) = nullptr;
		void (*setKeepAwake)(bool keepAwake) = nullptr;
		bool (*hasVibrator)() = nullptr;
		void (*vibrate)(i64 milliseconds, i32 amplitude) = nullptr;
		void (*cancelVibration)() = nullptr;
		i32 (*permissionStatus)(std::string_view name) = nullptr;
		void (*requestPermission)(std::string_view name) = nullptr;
		bool (*openURL)(std::string_view url) = nullptr;
		bool (*showErrorDialog)(std::string_view title, std::string_view text) = nullptr;
	};

	struct StartInfo {
		// global reference, owned by the bridge from here
		void* activity = nullptr;
		str filesDirectory;
		std::vector<str> arguments;
	};

	using GameEntry = int (*)(int argc, char** argv);

	class Bridge {
	public:
		Bridge() = default;
		~Bridge();
		Bridge(const Bridge&) = delete;
		Bridge& operator=(const Bridge&) = delete;

		bool Start(StartInfo&& info, GameEntry entry);
		bool IsGameRunning() const;
		bool HasGameStarted() const;
		// global reference, valid until next Drain on the game thread
		void* GetActivity() const;
		EventQueue& GetQueue() { return _queue; }

		void SetHooks(const JavaHooks& hooks);
		const JavaHooks& GetHooks() const { return _hooks; }
	private:
		static void* RunGame(void* bridge);

		EventQueue _queue;
		JavaHooks _hooks;
		mutable std::mutex _mutex;
		void* _activity = nullptr;
		bool _started = false;
		bool _running = false;
		GameEntry _entry = nullptr;
		std::vector<str> _arguments;
		pthread_t _game{};
		bool _joinable = false;
	};

	Bridge& GetBridge();

	void SetVM(void* javaVM);
	void* GetVM();
	void SetAssetManager(void* assetManager);
	void* GetAssetManager();
	void SetClassLoader(void* classLoader);
	void* GetClassLoader();

} // namespace Shalltear::Android
