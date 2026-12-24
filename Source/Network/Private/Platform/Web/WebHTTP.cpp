#include "HTTPBackend.h"

#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Memory.h"

#include <emscripten/threading.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <format>
#include <mutex>
#include <new>
#include <string_view>

extern "C" {
void ShalltearHostFetch(void* transfer, const char* method, const char* url, const char* headers, const Shalltear::u8* body,
						Shalltear::u32 bodyLength, int follow);
void ShalltearHostFetchNext(void* transfer);
void ShalltearHostFetchAbort(void* transfer);
}

namespace Shalltear::Net::HTTPBackend {

	namespace {

		constexpr u32 CHUNK_BYTES = 256 * 1024;
		// no final stage by then -> Transfer leaked (not freed under page)
		constexpr f64 FINAL_WAIT_SECONDS = 10.0;

		// must match WebNetworkHost.js's fetch layout
		enum class Stage : i32 {
			Waiting = 0,
			Head,
			Chunk,
			Done,
			Failed,
		};

		struct Transfer {
			std::atomic<i32> stage{static_cast<i32>(Stage::Waiting)};
			i32 status = 0;
			u32 length = 0;
			u32 total = 0;
			u8 buffer[CHUNK_BYTES];
		};
		static_assert(offsetof(Transfer, status) == 4 && offsetof(Transfer, length) == 8 && offsetof(Transfer, total) == 12);
		static_assert(offsetof(Transfer, buffer) == 16);

		bool SameName(std::string_view a, std::string_view b) {
			if (a.size() != b.size()) {
				return false;
			}
			for (size_t i = 0; i < a.size(); ++i) {
				const char x = a[i] >= 'A' && a[i] <= 'Z' ? static_cast<char>(a[i] - 'A' + 'a') : a[i];
				const char y = b[i] >= 'A' && b[i] <= 'Z' ? static_cast<char>(b[i] - 'A' + 'a') : b[i];
				if (x != y) {
					return false;
				}
			}
			return true;
		}

		bool StartsWith(std::string_view name, std::string_view prefix) {
			return name.size() >= prefix.size() && SameName(name.substr(0, prefix.size()), prefix);
		}

		// fetch standard's forbidden request headers, plus User-Agent (refused by Chrome)
		bool Reserved(std::string_view name) {
			constexpr std::string_view Names[] = {
				"Accept-Charset",
				"Accept-Encoding",
				"Access-Control-Request-Headers",
				"Access-Control-Request-Method",
				"Connection",
				"Content-Length",
				"Cookie",
				"Cookie2",
				"Date",
				"DNT",
				"Expect",
				"Host",
				"Keep-Alive",
				"Origin",
				"Referer",
				"Set-Cookie",
				"TE",
				"Trailer",
				"Transfer-Encoding",
				"Upgrade",
				"User-Agent",
				"Via",
			};
			for (std::string_view reserved : Names) {
				if (SameName(name, reserved)) {
					return true;
				}
			}
			return StartsWith(name, "Proxy-") || StartsWith(name, "Sec-");
		}

		Stage Wait(Transfer& transfer, f64 milliseconds) {
			const i32 seen = transfer.stage.load(std::memory_order_acquire);
			if (seen == static_cast<i32>(Stage::Waiting)) {
				emscripten_futex_wait(&transfer.stage, static_cast<u32>(seen), milliseconds);
			}
			return static_cast<Stage>(transfer.stage.load(std::memory_order_acquire));
		}

		void ReadHead(const Transfer& transfer, HTTP::Response& response) {
			response.status = static_cast<u32>(transfer.status > 0 ? transfer.status : 0);
			std::string_view text(reinterpret_cast<const char*>(transfer.buffer), transfer.length < CHUNK_BYTES ? transfer.length : CHUNK_BYTES);
			// 1st line is final URL, each other "name: value"
			bool first = true;
			while (!text.empty()) {
				const size_t end = text.find('\n');
				const std::string_view line = text.substr(0, end);
				text = end == std::string_view::npos ? std::string_view() : text.substr(end + 1);
				if (first) {
					first = false;
					if (!line.empty()) {
						response.url = str(line);
					}
					continue;
				}
				const size_t colon = line.find(':');
				if (colon == std::string_view::npos) {
					continue;
				}
				std::string_view value = line.substr(colon + 1);
				while (!value.empty() && value.front() == ' ') {
					value.remove_prefix(1);
				}
				response.headers.push_back({str(line.substr(0, colon)), str(value)});
			}
		}

	} // anonymous namespace

	bool IsAvailable() {
		return true;
	}

	void Shutdown() {}

	void Perform(const HTTP::Request& request, HTTP::Response& response, Control& control) {
		str headers;
		str dropped;
		for (const HTTP::Header& header : request.headers) {
			if (Reserved(header.name)) {
				dropped += dropped.empty() ? header.name : ", " + header.name;
				continue;
			}
			headers += std::format("{}: {}\n", header.name, header.value);
		}
		if (!dropped.empty()) {
			SLT_LOG_WARN("Network", "{} not sent to '{}' (header reserved by the browser)", dropped, request.url);
		}
		auto* transfer = static_cast<Transfer*>(Allocate(sizeof(Transfer), MemTag::Platform, alignof(Transfer)));
		new (transfer) Transfer();
		const str method(HTTP::GetMethodName(request.method));
		const bool sendsBody = request.method != HTTP::Method::Get && request.method != HTTP::Method::Head;
		{
			std::lock_guard<std::mutex> guard(control.abortLock);
			control.abort = [transfer] { ShalltearHostFetchAbort(transfer); };
		}
		ShalltearHostFetch(transfer, method.c_str(), request.url.c_str(), headers.c_str(), request.body.data(),
						   sendsBody ? static_cast<u32>(request.body.size()) : 0, request.maxRedirects > 0 ? 1 : 0);

		u64 received = 0;
		u64 total = 0;
		bool aborted = false;
		bool writeFailed = false;
		auto abortOnce = [&] {
			if (!aborted) {
				aborted = true;
				ShalltearHostFetchAbort(transfer);
			}
		};
		auto waitedSince = std::chrono::steady_clock::now();
		Stage stage = Stage::Waiting;
		for (;;) {
			stage = Wait(*transfer, 50.0);
			if (stage == Stage::Waiting) {
				if (control.cancelled && !aborted) {
					// repeated, earlier abort may have reached page before fetch
					waitedSince = std::chrono::steady_clock::now();
					abortOnce();
				}
				if (aborted && std::chrono::steady_clock::now() - waitedSince > std::chrono::duration<f64>(FINAL_WAIT_SECONDS)) {
					break;
				}
				continue;
			}
			if (stage == Stage::Done || stage == Stage::Failed) {
				break;
			}
			if (stage == Stage::Head) {
				ReadHead(*transfer, response);
				total = transfer->total;
			} else if (!aborted) {
				const std::span<const u8> bytes(transfer->buffer, transfer->length < CHUNK_BYTES ? transfer->length : CHUNK_BYTES);
				received += bytes.size();
				if (control.write && !control.write(bytes)) {
					writeFailed = true;
				}
				if (control.progress) {
					control.progress(received, total);
				}
			}
			// final stage written meanwhile should not be overwritten
			i32 handled = static_cast<i32>(stage);
			if (!transfer->stage.compare_exchange_strong(handled, static_cast<i32>(Stage::Waiting), std::memory_order_acq_rel)) {
				continue;
			}
			if (writeFailed) {
				waitedSince = std::chrono::steady_clock::now();
				abortOnce();
			} else {
				ShalltearHostFetchNext(transfer);
			}
		}
		{
			std::lock_guard<std::mutex> guard(control.abortLock);
			control.abort = nullptr;
		}
		if (stage == Stage::Done && !writeFailed) {
			response.result = HTTP::Result::Ok;
		} else if (control.cancelled) {
			response.result = control.timedOut ? HTTP::Result::TimedOut : HTTP::Result::Cancelled;
			response.error = control.timedOut ? "timed out" : "cancelled";
		} else {
			response.result = HTTP::Result::Failed;
			response.error = writeFailed ? str("can't write response body")
										 : std::format("request to '{}' failed (no network, or the server doesn't allow this origin)", request.url);
		}
		if (stage == Stage::Done || stage == Stage::Failed) {
			transfer->~Transfer();
			Free(transfer);
		}
	}

} // namespace Shalltear::Net::HTTPBackend
