#include "Web/WebServer.h"

#include "Shalltear/Core/Memory.h"

#include "Platform/EditorPlatform.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <system_error>

namespace Shalltear {

	namespace {

		namespace fs = std::filesystem;

		constexpr u32 POLL_MS = 100;
		constexpr size_t HEADER_LIMIT = 64 * 1024;
		constexpr u64 BODY_LIMIT = 8ull * 1024 * 1024;
		constexpr std::chrono::seconds RequestDeadline{10};
		constexpr size_t FILE_CHUNK = 256 * 1024;
		constexpr std::string_view Levels[] = {"trace", "debug", "info", "warn", "error", "fatal"};

		std::string_view Trim(std::string_view text) {
			const size_t begin = text.find_first_not_of(" \t\r\n");
			if (begin == std::string_view::npos) {
				return {};
			}
			return text.substr(begin, text.find_last_not_of(" \t\r\n") - begin + 1);
		}

		bool EqualsNoCase(std::string_view a, std::string_view b) {
			return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
					   return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
				   });
		}

		std::string_view HeaderValue(std::string_view headers, std::string_view name) {
			size_t at = 0;
			while (at < headers.size()) {
				const size_t end = headers.find("\r\n", at);
				const std::string_view line = headers.substr(at, end == std::string_view::npos ? std::string_view::npos : end - at);
				const size_t colon = line.find(':');
				if (colon != std::string_view::npos && EqualsNoCase(Trim(line.substr(0, colon)), name)) {
					return Trim(line.substr(colon + 1));
				}
				if (end == std::string_view::npos) {
					break;
				}
				at = end + 2;
			}
			return {};
		}

		bool ParseNumber(std::string_view text, u64& out) {
			const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), out);
			return !text.empty() && error == std::errc() && end == text.data() + text.size();
		}

		i32 HexDigit(char c) {
			if (c >= '0' && c <= '9') {
				return c - '0';
			}
			if (c >= 'a' && c <= 'f') {
				return c - 'a' + 10;
			}
			if (c >= 'A' && c <= 'F') {
				return c - 'A' + 10;
			}
			return -1;
		}

		bool Decode(std::string_view text, str& out) {
			out.clear();
			for (size_t at = 0; at < text.size(); ++at) {
				char c = text[at];
				if (c == '%') {
					const i32 high = at + 2 < text.size() ? HexDigit(text[at + 1]) : -1;
					const i32 low = at + 2 < text.size() ? HexDigit(text[at + 2]) : -1;
					if (high < 0 || low < 0) {
						return false;
					}
					c = static_cast<char>(high * 16 + low);
					at += 2;
				}
				if (c == '\0') {
					return false;
				}
				out += c;
			}
			return true;
		}

		std::string_view StatusText(int status) {
			switch (status) {
			case 200:
				return "OK";
			case 204:
				return "No Content";
			case 206:
				return "Partial Content";
			case 400:
				return "Bad Request";
			case 404:
				return "Not Found";
			case 405:
				return "Method Not Allowed";
			case 413:
				return "Payload Too Large";
			case 416:
				return "Range Not Satisfiable";
			default:
				return "Error";
			}
		}

		str Head(int status, std::string_view type, u64 length, std::string_view extra = {}) {
			return std::format("HTTP/1.1 {} {}\r\nContent-Type: {}\r\nContent-Length: {}\r\nCache-Control: no-store\r\n"
							   "Cross-Origin-Opener-Policy: same-origin\r\nCross-Origin-Embedder-Policy: require-corp\r\n"
							   "Cross-Origin-Resource-Policy: same-origin\r\nAccept-Ranges: bytes\r\n{}Connection: close\r\n\r\n",
							   status, StatusText(status), type, length, extra);
		}

		bool ParseRange(std::string_view value, u64 size, u64& first, u64& last) {
			if (!value.starts_with("bytes=") || value.find(',') != std::string_view::npos || size == 0) {
				return false;
			}
			value.remove_prefix(6);
			const size_t dash = value.find('-');
			if (dash == std::string_view::npos) {
				return false;
			}
			const std::string_view from = Trim(value.substr(0, dash));
			const std::string_view to = Trim(value.substr(dash + 1));
			if (from.empty()) {
				u64 suffix = 0;
				if (!ParseNumber(to, suffix) || suffix == 0) {
					return false;
				}
				first = suffix >= size ? 0 : size - suffix;
				last = size - 1;
				return true;
			}
			if (!ParseNumber(from, first) || first >= size) {
				return false;
			}
			if (to.empty()) {
				last = size - 1;
				return true;
			}
			if (!ParseNumber(to, last) || last < first) {
				return false;
			}
			last = std::min(last, size - 1);
			return true;
		}

		bool Inside(const fs::path& root, const fs::path& candidate) {
			const auto [rootEnd, candidateAt] = std::mismatch(root.begin(), root.end(), candidate.begin(), candidate.end());
			return rootEnd == root.end() && candidateAt != candidate.end();
		}

	} // anonymous namespace

	WebServer::~WebServer() {
		Stop();
	}

	bool WebServer::Start(Options options, str& outError) {
		Stop();
		std::error_code ec;
		if (!fs::is_directory(fs::path(options.folder), ec)) {
			outError = std::format("'{}' isn't a folder", options.folder);
			return false;
		}
		_options = std::move(options);
		if (!EditorPlatform::ListenLocal(_options.port, _listener, _port, outError)) {
			return false;
		}
		{
			std::lock_guard lock(_outputMutex);
			_lines.clear();
			_exitCode.reset();
			_abort.clear();
		}
		_stopping = false;
		_running = true;
		_acceptThread = std::thread([this] { Accept(); });
		return true;
	}

	void WebServer::Stop() {
		if (!_running) {
			return;
		}
		_stopping = true;
		if (_acceptThread.joinable()) {
			_acceptThread.join();
		}
		Prune(true);
		EditorPlatform::CloseLocal(_listener);
		_listener = -1;
		_running = false;
	}

	str WebServer::GetAddress() const {
		return std::format("http://localhost:{}", _port);
	}

	void WebServer::TakeLines(Vector<WebLogLine>& out) {
		std::lock_guard lock(_outputMutex);
		for (WebLogLine& line : _lines) {
			out.push_back(std::move(line));
		}
		_lines.clear();
	}

	std::optional<i32> WebServer::TakeExitCode() {
		std::lock_guard lock(_outputMutex);
		const std::optional<i32> code = _exitCode;
		_exitCode.reset();
		return code;
	}

	str WebServer::TakeAbort() {
		std::lock_guard lock(_outputMutex);
		str reason;
		std::swap(reason, _abort);
		return reason;
	}

	std::string_view WebServer::ContentTypeOf(std::string_view path) {
		const size_t dot = path.find_last_of('.');
		const std::string_view extension = dot == std::string_view::npos ? std::string_view() : path.substr(dot);
		for (const auto& [suffix, type] : {std::pair<std::string_view, std::string_view>{".html", "text/html"},
										   {".js", "text/javascript"},
										   {".wasm", "application/wasm"},
										   {".json", "application/json"},
										   {".webmanifest", "application/manifest+json"},
										   {".png", "image/png"},
										   {".txt", "text/plain"},
										   {".slpak", "application/octet-stream"}}) {
			if (EqualsNoCase(extension, suffix)) {
				return type;
			}
		}
		return "application/octet-stream";
	}

	bool WebServer::ParseLogLine(std::string_view line, WebLogLine& out) {
		line = Trim(line);
		if (line.empty()) {
			return false;
		}
		const size_t space = line.find(' ');
		const std::string_view word = line.substr(0, space);
		out = WebLogLine{};
		for (size_t index = 0; index < std::size(Levels); ++index) {
			if (word == Levels[index]) {
				out.level = static_cast<LogLevel>(index);
				line = space == std::string_view::npos ? std::string_view() : line.substr(space + 1);
				break;
			}
		}
		if (line.starts_with('[')) {
			const size_t close = line.find("] ");
			if (close != std::string_view::npos) {
				out.category = str(line.substr(1, close - 1));
				line.remove_prefix(close + 2);
			}
			const size_t origin = line.rfind(" @");
			const size_t colon = origin == std::string_view::npos ? std::string_view::npos : line.rfind(':');
			u64 number = 0;
			if (origin != std::string_view::npos && colon != std::string_view::npos && colon > origin + 2 && ParseNumber(line.substr(colon + 1), number)) {
				out.file = str(line.substr(origin + 2, colon - origin - 2));
				out.line = static_cast<u32>(number);
				line = line.substr(0, origin);
			}
		}
		out.text = str(line);
		return true;
	}

	void WebServer::Prune(bool all) {
		std::lock_guard lock(_connectionsMutex);
		for (auto it = _connections.begin(); it != _connections.end();) {
			if (all || it->done) {
				if (it->thread.joinable()) {
					it->thread.join();
				}
				it = _connections.erase(it);
			} else {
				++it;
			}
		}
	}

	void WebServer::Accept() {
		while (!_stopping) {
			i64 client = -1;
			if (!EditorPlatform::AcceptLocal(_listener, client, POLL_MS)) {
				Prune(false);
				continue;
			}
			std::lock_guard lock(_connectionsMutex);
			Connection& connection = _connections.emplace_back();
			connection.thread = std::thread([this, client, &connection] {
				Serve(client);
				EditorPlatform::CloseLocal(client);
				connection.done = true;
			});
		}
	}

	void WebServer::Serve(i64 client) {
		str request;
		char buffer[16 * 1024];
		const auto deadline = std::chrono::steady_clock::now() + RequestDeadline;
		auto receive = [&]() {
			u32 count = 0;
			const EditorPlatform::SocketRead read = EditorPlatform::ReceiveLocal(client, buffer, sizeof(buffer), POLL_MS, count);
			if (read == EditorPlatform::SocketRead::Data) {
				request.append(buffer, count);
			}
			return read != EditorPlatform::SocketRead::Closed && !_stopping && std::chrono::steady_clock::now() < deadline;
		};
		size_t headerEnd = str::npos;
		while ((headerEnd = request.find("\r\n\r\n")) == str::npos) {
			if (request.size() > HEADER_LIMIT || !receive()) {
				return;
			}
		}
		const std::string_view head(request.data(), headerEnd);
		const size_t lineEnd = head.find("\r\n");
		const std::string_view requestLine = head.substr(0, lineEnd);
		const std::string_view headers = lineEnd == std::string_view::npos ? std::string_view() : head.substr(lineEnd + 2);
		const size_t first = requestLine.find(' ');
		const size_t second = first == std::string_view::npos ? std::string_view::npos : requestLine.find(' ', first + 1);
		if (second == std::string_view::npos) {
			EditorPlatform::SendLocal(client, Head(400, "text/plain", 0));
			return;
		}
		const str method(requestLine.substr(0, first));
		const str target(requestLine.substr(first + 1, second - first - 1));
		++_requests;
		if (method == "GET" || method == "HEAD") {
			ServeFile(client, method, target, HeaderValue(headers, "Range"));
			return;
		}
		if (method != "POST") {
			EditorPlatform::SendLocal(client, Head(405, "text/plain", 0));
			return;
		}
		u64 length = 0;
		if (!ParseNumber(HeaderValue(headers, "Content-Length"), length) || length > BODY_LIMIT) {
			EditorPlatform::SendLocal(client, Head(length > BODY_LIMIT ? 413 : 400, "text/plain", 0));
			return;
		}
		const size_t bodyStart = headerEnd + 4;
		while (request.size() - bodyStart < length) {
			if (!receive()) {
				return;
			}
		}
		const std::string_view body(request.data() + bodyStart, static_cast<size_t>(length));
		const std::string_view path = std::string_view(target).substr(0, target.find('?'));
		if (path == "/log") {
			Vector<WebLogLine> lines{GetMemoryResource(MemTag::Editor)};
			for (size_t at = 0; at < body.size();) {
				const size_t end = std::min(body.find('\n', at), body.size());
				WebLogLine line;
				if (ParseLogLine(body.substr(at, end - at), line)) {
					lines.push_back(std::move(line));
				}
				at = end + 1;
			}
			std::lock_guard lock(_outputMutex);
			for (WebLogLine& line : lines) {
				_lines.push_back(std::move(line));
			}
		} else if (path == "/exit") {
			u64 code = 0;
			const std::string_view text = Trim(body);
			const bool negative = text.starts_with('-');
			ParseNumber(negative ? text.substr(1) : text, code);
			std::lock_guard lock(_outputMutex);
			_exitCode = negative ? -static_cast<i32>(code) : static_cast<i32>(code);
		} else if (path == "/abort") {
			std::lock_guard lock(_outputMutex);
			_abort = str(Trim(body));
		} else {
			EditorPlatform::SendLocal(client, Head(404, "text/plain", 0));
			return;
		}
		EditorPlatform::SendLocal(client, Head(204, "text/plain", 0));
	}

	void WebServer::ServeFile(i64 client, std::string_view method, std::string_view target, std::string_view range) {
		const bool head = method == "HEAD";
		auto notFound = [client, head]() {
			constexpr std::string_view body = "not found";
			EditorPlatform::SendLocal(client, Head(404, "text/plain", body.size()) + (head ? str() : str(body)));
		};
		str relative;
		if (!Decode(target.substr(0, target.find('?')), relative) || !relative.starts_with('/')) {
			notFound();
			return;
		}
		std::error_code ec;
		const fs::path root = fs::weakly_canonical(fs::path(_options.folder), ec);
		fs::path file = fs::weakly_canonical(root / fs::path(relative.substr(1)), ec);
		if (ec || !Inside(root, file) || !fs::is_regular_file(file, ec)) {
			const fs::path name = fs::path(relative).filename();
			const fs::path debug = fs::path(_options.debugFolder) / name;
			if (_options.debugFolder.empty() || !name.generic_string().ends_with(".debug.wasm") || !fs::is_regular_file(debug, ec)) {
				notFound();
				return;
			}
			file = debug;
		}
		const u64 size = static_cast<u64>(fs::file_size(file, ec));
		if (ec) {
			notFound();
			return;
		}
		u64 first = 0;
		u64 last = size == 0 ? 0 : size - 1;
		int status = 200;
		str extra;
		if (!range.empty()) {
			if (!ParseRange(range, size, first, last)) {
				EditorPlatform::SendLocal(client, Head(416, "text/plain", 0, std::format("Content-Range: bytes */{}\r\n", size)));
				return;
			}
			status = 206;
			extra = std::format("Content-Range: bytes {}-{}/{}\r\n", first, last, size);
		}
		const u64 length = size == 0 ? 0 : last - first + 1;
		if (!EditorPlatform::SendLocal(client, Head(status, ContentTypeOf(file.generic_string()), length, extra)) || head) {
			return;
		}
		std::ifstream stream(file, std::ios::binary);
		stream.seekg(static_cast<std::streamoff>(first));
		str chunk(FILE_CHUNK, '\0');
		for (u64 left = length; left > 0 && !_stopping;) {
			stream.read(chunk.data(), static_cast<std::streamsize>(std::min<u64>(left, FILE_CHUNK)));
			const size_t got = static_cast<size_t>(stream.gcount());
			if (got == 0 || !EditorPlatform::SendLocal(client, std::string_view(chunk.data(), got))) {
				return;
			}
			left -= got;
		}
	}

} // namespace Shalltear
