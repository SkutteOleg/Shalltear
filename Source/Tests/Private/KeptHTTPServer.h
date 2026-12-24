#pragma once

#include "Shalltear/Core/Types.h"
#include "Shalltear/Network/Address.h"
#include "Shalltear/Network/Socket.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <format>
#include <memory>
#include <string_view>
#include <thread>
#include <vector>

namespace Shalltear {

	class KeptHTTPServer {
	public:
		enum class Drop : u8 {
			Never,
			OnReuse,
			Always,
		};

		explicit KeptHTTPServer(u32 batch = 1, Drop drop = Drop::Never) : _batch(batch), _drop(drop) {
			str error;
			_listener = Net::TCPListener::Listen(Net::Address::Loopback(0), &error);
			EXPECT_NE(_listener, nullptr) << error;
			if (_listener) {
				_thread = std::thread([this] { Loop(); });
			}
		}

		~KeptHTTPServer() {
			_stop = true;
			if (_thread.joinable()) {
				_thread.join();
			}
		}

		KeptHTTPServer(const KeptHTTPServer&) = delete;
		KeptHTTPServer& operator=(const KeptHTTPServer&) = delete;

		str URL(std::string_view path) const { return std::format("http://127.0.0.1:{}{}", Port(), path); }
		u16 Port() const { return _listener ? _listener->GetPort() : 0; }
		void DropIdle() { _dropIdle = true; }

		std::atomic<u32> accepted{0};
		std::atomic<u32> served{0};
		std::atomic<u32> stalled{0};
		std::atomic<u32> ended{0};
		std::atomic<u32> dropped{0};
	private:
		struct Peer {
			std::unique_ptr<Net::TCPSocket> socket;
			str input;
			u32 answered = 0;
			bool stalled = false;
			bool closed = false;
		};

		struct Pending {
			Peer* peer = nullptr;
			str method;
			str path;
			str body;
		};

		static size_t FindLength(std::string_view head) {
			constexpr std::string_view Name = "content-length:";
			for (size_t at = 0; at + Name.size() <= head.size(); ++at) {
				bool same = true;
				for (size_t i = 0; i < Name.size() && same; ++i) {
					const char c = head[at + i];
					same = (c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c) == Name[i];
				}
				if (same) {
					return std::strtoull(str(head.substr(at + Name.size())).c_str(), nullptr, 10);
				}
			}
			return 0;
		}

		void Take(Peer& peer, std::vector<Pending>& pending) {
			while (!peer.stalled) {
				const size_t headerEnd = peer.input.find("\r\n\r\n");
				if (headerEnd == str::npos) {
					return;
				}
				const size_t bodySize = FindLength(std::string_view(peer.input).substr(0, headerEnd));
				if (peer.input.size() < headerEnd + 4 + bodySize) {
					return;
				}
				Pending request;
				request.peer = &peer;
				request.method = peer.input.substr(0, peer.input.find(' '));
				const size_t pathStart = request.method.size() + 1;
				request.path = peer.input.substr(pathStart, peer.input.find(' ', pathStart) - pathStart);
				request.body = peer.input.substr(headerEnd + 4, bodySize);
				peer.input.erase(0, headerEnd + 4 + bodySize);
				if (_drop == Drop::Always || (_drop == Drop::OnReuse && peer.answered > 0)) {
					peer.socket->Close();
					peer.closed = true;
					peer.input.clear();
					++dropped;
					return;
				}
				pending.push_back(std::move(request));
			}
		}

		void Write(Peer& peer, std::string_view text) {
			size_t at = 0;
			while (at < text.size() && !_stop) {
				const size_t sent = peer.socket->Send({reinterpret_cast<const u8*>(text.data()) + at, text.size() - at});
				if (sent == 0) {
					if (peer.socket->GetState() != Net::SocketState::Open) {
						return;
					}
					std::this_thread::sleep_for(std::chrono::milliseconds(1));
				}
				at += sent;
			}
		}

		void Answer(const Pending& request) {
			Peer& peer = *request.peer;
			if (request.path == "/hello") {
				Write(peer, "HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhello");
			} else if (request.path == "/port") {
				const str port = std::to_string(Port());
				Write(peer, std::format("HTTP/1.1 200 OK\r\nContent-Length: {}\r\n\r\n{}", port.size(), port));
			} else if (request.path == "/echo") {
				const std::string_view body = request.method == "HEAD" ? std::string_view() : std::string_view(request.body);
				Write(peer, std::format("HTTP/1.1 200 OK\r\nX-Method: {}\r\nContent-Length: {}\r\n\r\n{}", request.method, request.body.size(), body));
			} else if (request.path == "/redirect") {
				Write(peer, "HTTP/1.1 302 Found\r\nLocation: /hello\r\nContent-Length: 6\r\n\r\nmoved!");
			} else if (request.path == "/stall") {
				Write(peer, "HTTP/1.1 200 OK\r\nContent-Length: 1048576\r\n\r\n" + str(1000, 'x'));
				peer.stalled = true;
				++stalled;
			} else {
				Write(peer, "HTTP/1.1 404 Not Found\r\nContent-Length: 7\r\n\r\nmissing");
			}
			++peer.answered;
			++served;
		}

		void Loop() {
			std::vector<std::unique_ptr<Peer>> peers;
			std::vector<Pending> pending;
			while (!_stop) {
				while (std::unique_ptr<Net::TCPSocket> socket = _listener->Accept()) {
					++accepted;
					auto peer = std::make_unique<Peer>();
					peer->socket = std::move(socket);
					peers.push_back(std::move(peer));
				}
				for (const std::unique_ptr<Peer>& peer : peers) {
					u8 buffer[8192];
					size_t read = 0;
					while ((read = peer->socket->Receive(buffer)) > 0) {
						peer->input.append(reinterpret_cast<const char*>(buffer), read);
					}
					Take(*peer, pending);
				}
				if (!pending.empty() && pending.size() >= _batch) {
					for (const Pending& request : pending) {
						Answer(request);
					}
					pending.clear();
				}
				if (_dropIdle.exchange(false)) {
					for (const std::unique_ptr<Peer>& peer : peers) {
						const bool waiting = std::any_of(pending.begin(), pending.end(), [&](const Pending& request) { return request.peer == peer.get(); });
						if (!waiting && !peer->stalled && peer->input.empty()) {
							peer->socket->Close();
							peer->closed = true;
							++dropped;
						}
					}
				}
				for (size_t i = 0; i < peers.size();) {
					Peer& peer = *peers[i];
					const Net::SocketState state = peer.socket->GetState();
					if (peer.closed || state == Net::SocketState::Closed || state == Net::SocketState::Failed) {
						if (!peer.closed) {
							++ended;
						}
						std::erase_if(pending, [&](const Pending& request) { return request.peer == &peer; });
						peers.erase(peers.begin() + static_cast<std::ptrdiff_t>(i));
						continue;
					}
					++i;
				}
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			}
		}

		const u32 _batch;
		const Drop _drop;
		std::unique_ptr<Net::TCPListener> _listener;
		std::thread _thread;
		std::atomic<bool> _stop{false};
		std::atomic<bool> _dropIdle{false};
	};

} // namespace Shalltear
