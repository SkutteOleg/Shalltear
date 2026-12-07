#include "WebSocketBackend.h"

#include <emscripten/emscripten.h>

#include <cstdlib>
#include <cstring>
#include <format>
#include <mutex>

extern "C" {
void ShalltearHostSocketOpen(Shalltear::u32 id, const char* url, const char* protocols);
void ShalltearHostSocketSend(Shalltear::u32 id, Shalltear::u8* bytes, Shalltear::u32 length, int text);
void ShalltearHostSocketClose(Shalltear::u32 id, int code, char* reason);
}

namespace Shalltear::Net {

	namespace {

		// must match WebNetworkHost.js's socket events
		enum class PageEvent : i32 {
			Opened = 1,
			Text,
			Bytes,
			Closed,
			Failed,
		};

		struct Pending {
			PageEvent kind = PageEvent::Failed;
			i32 code = 0;
			// malloc'd by page, freed here
			u8* bytes = nullptr;
			u32 length = 0;
		};

		struct PageCore;

		struct Registry {
			std::mutex lock;
			Vector<std::pair<u32, std::weak_ptr<PageCore>>> cores{GetMemoryResource(MemTag::Platform)};
			u32 next = 1;
		};

		Registry& GetRegistry() {
			static Registry registry;
			return registry;
		}

		void Forget(u32 id) {
			Registry& registry = GetRegistry();
			std::lock_guard<std::mutex> guard(registry.lock);
			std::erase_if(registry.cores, [id](const auto& entry) { return entry.first == id; });
		}

		struct PageCore final : WebSocketCore {
			u32 id = 0;
			str url;
			bool abandoned = false;
			// pushed by page thread, drained by main thread
			std::mutex lock;
			Vector<Pending> pending{GetMemoryResource(MemTag::Platform)};

			~PageCore() override {
				Forget(id);
				for (const Pending& event : pending) {
					std::free(event.bytes);
				}
			}

			void Push(const Pending& event) {
				std::lock_guard<std::mutex> guard(lock);
				pending.push_back(event);
			}

			void Pump(bool, bool) override {
				Vector<Pending> events{GetMemoryResource(MemTag::Platform)};
				{
					std::lock_guard<std::mutex> guard(lock);
					events.swap(pending);
				}
				for (const Pending& event : events) {
					const std::string_view text(reinterpret_cast<const char*>(event.bytes), event.bytes ? event.length : 0);
					switch (event.kind) {
					case PageEvent::Opened:
						Opened(str(text));
						break;
					case PageEvent::Text:
					case PageEvent::Bytes: {
						WebSocketMessage message;
						message.bytes.assign(event.bytes, event.bytes + (event.bytes ? event.length : 0));
						message.text = event.kind == PageEvent::Text;
						Received(std::move(message));
						break;
					}
					case PageEvent::Closed:
						Ended(static_cast<u16>(event.code), str(text));
						break;
					case PageEvent::Failed:
						Failed(event.code == 1009 ? std::format("'{}' sent a message over 16 MiB", url)
												  : std::format("WebSocket to '{}' failed (no network, or the server refused the upgrade)", url));
						break;
					}
					std::free(event.bytes);
				}
			}

			bool Send(std::span<const u8> bytes, bool text) override {
				auto* copy = static_cast<u8*>(std::malloc(bytes.empty() ? 1 : bytes.size()));
				if (!copy) {
					return false;
				}
				if (!bytes.empty()) {
					std::memcpy(copy, bytes.data(), bytes.size());
				}
				ShalltearHostSocketSend(id, copy, static_cast<u32>(bytes.size()), text ? 1 : 0);
				return true;
			}

			void Close(u16 code, std::string_view reason) override {
				auto* copy = static_cast<char*>(std::malloc(reason.size() + 1));
				if (copy) {
					std::memcpy(copy, reason.data(), reason.size());
					copy[reason.size()] = '\0';
				}
				ShalltearHostSocketClose(id, code, copy);
			}

			void Abandon() override {
				if (abandoned) {
					return;
				}
				abandoned = true;
				Forget(id);
				if (state == SocketState::Connecting || state == SocketState::Open) {
					Close(1000, {});
				}
			}
		};

	} // anonymous namespace

	namespace WebSocketBackend {

		bool IsAvailable() {
			return true;
		}

		std::shared_ptr<WebSocketCore> Connect(const WebSocketURL& url, std::span<const str> protocols) {
			auto core = std::make_shared<PageCore>();
			core->url = url.text;
			{
				Registry& registry = GetRegistry();
				std::lock_guard<std::mutex> guard(registry.lock);
				core->id = registry.next++;
				registry.cores.emplace_back(core->id, core);
			}
			str offered;
			for (const str& protocol : protocols) {
				offered += offered.empty() ? protocol : "," + protocol;
			}
			ShalltearHostSocketOpen(core->id, url.text.c_str(), offered.c_str());
			return core;
		}

	} // namespace WebSocketBackend

} // namespace Shalltear::Net

// page thread: queued for main thread's next Dispatch
extern "C" EMSCRIPTEN_KEEPALIVE void ShalltearWebSocketEvent(Shalltear::u32 id, Shalltear::i32 kind, Shalltear::i32 code, Shalltear::u8* bytes, Shalltear::u32 length) {
	using namespace Shalltear::Net;
	std::shared_ptr<PageCore> core;
	{
		Registry& registry = GetRegistry();
		std::lock_guard<std::mutex> guard(registry.lock);
		for (const auto& entry : registry.cores) {
			if (entry.first == id) {
				core = entry.second.lock();
			}
		}
	}
	if (!core) {
		std::free(bytes);
		return;
	}
	core->Push({static_cast<PageEvent>(kind), code, bytes, length});
}
