#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/Editor/EditorAPI.h"

#include <atomic>
#include <list>
#include <mutex>
#include <optional>
#include <string_view>
#include <thread>

namespace Shalltear {

	struct WebLogLine {
		LogLevel level = LogLevel::Info;
		str category;
		str text;
		str file;
		u32 line = 0;
	};

	class SHALLTEAR_EDITOR_API WebServer {
	public:
		struct Options {
			str folder;
			str debugFolder;
			u16 port = 0;
		};

		WebServer() = default;
		~WebServer();

		WebServer(const WebServer&) = delete;
		WebServer& operator=(const WebServer&) = delete;

		bool Start(Options options, str& outError);
		void Stop();

		bool IsRunning() const { return _running; }
		u16 GetPort() const { return _port; }
		u32 GetRequestCount() const { return _requests; }
		str GetAddress() const;

		void TakeLines(Vector<WebLogLine>& out);
		std::optional<i32> TakeExitCode();
		str TakeAbort();

		static std::string_view ContentTypeOf(std::string_view path);
		static bool ParseLogLine(std::string_view line, WebLogLine& out);
	private:
		struct Connection {
			std::thread thread;
			std::atomic<bool> done{false};
		};

		void Accept();
		void Serve(i64 client);
		void ServeFile(i64 client, std::string_view method, std::string_view target, std::string_view range);
		void Prune(bool all);

		Options _options;
		i64 _listener = -1;
		u16 _port = 0;
		std::atomic<bool> _running{false};
		std::atomic<bool> _stopping{false};
		std::atomic<u32> _requests{0};
		std::thread _acceptThread;
		std::mutex _connectionsMutex;
		std::list<Connection> _connections;
		std::mutex _outputMutex;
		Vector<WebLogLine> _lines;
		std::optional<i32> _exitCode;
		str _abort;
	};

} // namespace Shalltear
