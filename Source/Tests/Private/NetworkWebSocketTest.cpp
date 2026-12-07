#include "TestsPCH.h"

#include "TestPlatform.h"
#include "WebSocketBackend.h"

#include "Shalltear/Network/Address.h"
#include "Shalltear/Network/Socket.h"
#include "Shalltear/Network/WebSocket.h"

#include <atomic>
#include <chrono>
#include <format>
#include <thread>

using namespace Shalltear;
using namespace Shalltear::Net;

namespace {

	template <typename Done>
	bool WaitFor(Done done, f64 seconds = 10.0) {
		const auto until = std::chrono::steady_clock::now() + std::chrono::duration<f64>(seconds);
		while (!done()) {
			if (std::chrono::steady_clock::now() > until) {
				return false;
			}
			Net::Dispatch();
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		return true;
	}

	std::span<const u8> Bytes(std::string_view text) {
		return {reinterpret_cast<const u8*>(text.data()), text.size()};
	}

	str Text(const Vector<u8>& bytes) {
		return str(reinterpret_cast<const char*>(bytes.data()), bytes.size());
	}

	enum class Mode : u8 {
		Echo,
		Refuse,
		Fragment,
		PingFirst,
		CloseFirst,
		Oversized,
	};

	class EchoServer {
	public:
		explicit EchoServer(Mode mode) : _mode(mode) {
			str error;
			_listener = TCPListener::Listen(Address::Loopback(0), &error);
			EXPECT_NE(_listener, nullptr) << error;
			if (_listener) {
				_thread = std::thread([this] { Loop(); });
			}
		}

		~EchoServer() {
			_stop = true;
			if (_thread.joinable()) {
				_thread.join();
			}
		}

		str URL() const { return std::format("ws://127.0.0.1:{}/socket", _listener ? _listener->GetPort() : 0); }

		std::atomic<u32> pongs{0};
		std::atomic<u32> clientCloseCode{0};
	private:
		bool Fill(TCPSocket& socket, Vector<u8>& buffer, size_t count) {
			u8 chunk[4096];
			while (buffer.size() < count && !_stop) {
				const size_t read = socket.Receive(chunk);
				if (read == 0) {
					if (socket.GetState() != SocketState::Open) {
						return false;
					}
					std::this_thread::sleep_for(std::chrono::milliseconds(1));
					continue;
				}
				buffer.insert(buffer.end(), chunk, chunk + read);
			}
			return buffer.size() >= count;
		}

		void Write(TCPSocket& socket, std::span<const u8> bytes) {
			size_t sent = 0;
			while (sent < bytes.size() && !_stop && socket.GetState() == SocketState::Open) {
				const size_t now = socket.Send(bytes.subspan(sent));
				sent += now;
				if (now == 0) {
					std::this_thread::sleep_for(std::chrono::milliseconds(1));
				}
			}
		}

		void Frame(TCPSocket& socket, u8 opcode, std::span<const u8> payload, bool fin = true, u64 claimed = ~0ull) {
			Vector<u8> frame{GetMemoryResource(MemTag::Platform)};
			const u64 length = claimed != ~0ull ? claimed : payload.size();
			frame.push_back(static_cast<u8>((fin ? 0x80 : 0) | opcode));
			if (length < 126) {
				frame.push_back(static_cast<u8>(length));
			} else if (length <= 0xFFFF) {
				frame.push_back(126);
				frame.push_back(static_cast<u8>(length >> 8));
				frame.push_back(static_cast<u8>(length));
			} else {
				frame.push_back(127);
				for (int shift = 56; shift >= 0; shift -= 8) {
					frame.push_back(static_cast<u8>(length >> shift));
				}
			}
			frame.insert(frame.end(), payload.begin(), payload.end());
			Write(socket, frame);
		}

		bool ReadFrame(TCPSocket& socket, Vector<u8>& inbox, u8& opcode, Vector<u8>& payload) {
			if (!Fill(socket, inbox, 2)) {
				return false;
			}
			opcode = inbox[0] & 0x0F;
			u64 length = inbox[1] & 0x7F;
			size_t header = 2;
			if (length == 126) {
				if (!Fill(socket, inbox, 4)) {
					return false;
				}
				length = (u64(inbox[2]) << 8) | inbox[3];
				header = 4;
			} else if (length == 127) {
				if (!Fill(socket, inbox, 10)) {
					return false;
				}
				length = 0;
				for (size_t i = 2; i < 10; ++i) {
					length = (length << 8) | inbox[i];
				}
				header = 10;
			}
			if (!Fill(socket, inbox, header + 4 + length)) {
				return false;
			}
			const u8* mask = &inbox[header];
			payload.assign(inbox.begin() + static_cast<std::ptrdiff_t>(header + 4), inbox.begin() + static_cast<std::ptrdiff_t>(header + 4 + length));
			for (size_t i = 0; i < payload.size(); ++i) {
				payload[i] ^= mask[i % 4];
			}
			inbox.erase(inbox.begin(), inbox.begin() + static_cast<std::ptrdiff_t>(header + 4 + length));
			return true;
		}

		void Loop() {
			std::unique_ptr<TCPSocket> socket;
			while (!_stop && !socket) {
				socket = _listener->Accept();
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			}
			if (!socket) {
				return;
			}
			Vector<u8> inbox{GetMemoryResource(MemTag::Platform)};
			str head;
			while (head.find("\r\n\r\n") == str::npos) {
				const size_t before = inbox.size();
				if (!Fill(*socket, inbox, before + 1)) {
					return;
				}
				head.assign(reinterpret_cast<const char*>(inbox.data()), inbox.size());
			}
			const size_t end = head.find("\r\n\r\n") + 4;
			inbox.erase(inbox.begin(), inbox.begin() + static_cast<std::ptrdiff_t>(end));
			const size_t keyAt = head.find("Sec-WebSocket-Key: ");
			const str key = keyAt == str::npos ? str() : head.substr(keyAt + 19, head.find("\r\n", keyAt) - keyAt - 19);
			if (_mode == Mode::Refuse) {
				const std::string_view refusal = "HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\n\r\n";
				Write(*socket, Bytes(refusal));
				socket->Close();
				return;
			}
			const str reply = std::format("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: {}\r\n\r\n",
										  WebSocketAcceptKey(key));
			Write(*socket, Bytes(reply));
			if (_mode == Mode::PingFirst) {
				Frame(*socket, 9, Bytes("hi"));
			} else if (_mode == Mode::CloseFirst) {
				const str payload = str("\x0F\xA1") + "bye";
				Frame(*socket, 8, Bytes(payload));
			} else if (_mode == Mode::Oversized) {
				Frame(*socket, 2, Bytes("start"), true, (17u << 20));
			}
			u8 opcode = 0;
			Vector<u8> payload{GetMemoryResource(MemTag::Platform)};
			while (!_stop && ReadFrame(*socket, inbox, opcode, payload)) {
				if (opcode == 10) {
					pongs.fetch_add(1);
				} else if (opcode == 9) {
					Frame(*socket, 10, payload);
				} else if (opcode == 8) {
					clientCloseCode = payload.size() >= 2 ? static_cast<u32>((payload[0] << 8) | payload[1]) : 1005u;
					Frame(*socket, 8, payload);
					break;
				} else if (_mode == Mode::Fragment && payload.size() >= 3) {
					const size_t third = payload.size() / 3;
					Frame(*socket, opcode, std::span<const u8>(payload).subspan(0, third), false);
					Frame(*socket, 0, std::span<const u8>(payload).subspan(third, third), false);
					Frame(*socket, 0, std::span<const u8>(payload).subspan(2 * third), true);
				} else {
					Frame(*socket, opcode, payload);
				}
			}
			for (int i = 0; i < 200 && !_stop && socket->GetState() == SocketState::Open; ++i) {
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			}
			socket->Close();
		}

		Mode _mode;
		std::unique_ptr<TCPListener> _listener;
		std::thread _thread;
		std::atomic<bool> _stop{false};
	};

	struct Watch {
		u32 opened = 0;
		u32 messages = 0;
		u32 closed = 0;
		u32 failed = 0;

		WebSocketCallback Callback() {
			return [this](WebSocketEvent event) {
				switch (event) {
				case WebSocketEvent::Opened:
					++opened;
					break;
				case WebSocketEvent::Message:
					++messages;
					break;
				case WebSocketEvent::Closed:
					++closed;
					break;
				case WebSocketEvent::Failed:
					++failed;
					break;
				}
			};
		}
	};

	class WebSocketTest : public ::testing::Test {
	protected:
		void SetUp() override {
			if (!WebSocket::IsAvailable()) {
				GTEST_SKIP() << "no WebSocket client on this platform";
			}
		}
	};

} // anonymous namespace

TEST_F(WebSocketTest, EchoesTextAndBytes) {
	std::unique_ptr<EchoServer> server;
	const str origin = TestPlatform::PageOrigin();
	str url = origin.empty() ? str() : "ws" + origin.substr(4) + "/test/socket";
	if (url.empty()) {
		if (!TestPlatform::HasSockets()) {
			GTEST_SKIP() << "the test server needs sockets";
		}
		server = std::make_unique<EchoServer>(Mode::Echo);
		url = server->URL();
	}
	Watch watch;
	std::unique_ptr<WebSocket> socket = WebSocket::Connect(url);
	socket->SetCallback(watch.Callback());
	ASSERT_TRUE(WaitFor([&] { return watch.opened == 1 || watch.failed > 0; })) << socket->GetError();
	ASSERT_EQ(socket->GetState(), SocketState::Open) << socket->GetError();
	EXPECT_TRUE(socket->SendText("hello"));
	const u8 bytes[] = {0, 1, 2, 255};
	EXPECT_TRUE(socket->SendBytes(bytes));
	ASSERT_TRUE(WaitFor([&] { return watch.messages >= 2; }));
	WebSocketMessage message;
	ASSERT_TRUE(socket->Receive(message));
	EXPECT_TRUE(message.text);
	EXPECT_EQ(Text(message.bytes), "hello");
	ASSERT_TRUE(socket->Receive(message));
	EXPECT_FALSE(message.text);
	EXPECT_EQ(message.bytes, Vector<u8>(std::begin(bytes), std::end(bytes)));
	EXPECT_FALSE(socket->Receive(message));
	socket->Close(1000, "done");
	EXPECT_TRUE(WaitFor([&] { return watch.closed == 1; }));
	EXPECT_EQ(socket->GetCloseCode(), 1000);
}

TEST_F(WebSocketTest, FragmentsJoin) {
	if (!TestPlatform::HasSockets()) {
		GTEST_SKIP() << "the test server needs sockets";
	}
	EchoServer server(Mode::Fragment);
	Watch watch;
	std::unique_ptr<WebSocket> socket = WebSocket::Connect(server.URL());
	socket->SetCallback(watch.Callback());
	ASSERT_TRUE(WaitFor([&] { return watch.opened == 1; })) << socket->GetError();
	EXPECT_TRUE(socket->SendText("abcdefghi"));
	ASSERT_TRUE(WaitFor([&] { return watch.messages == 1; }));
	WebSocketMessage message;
	ASSERT_TRUE(socket->Receive(message));
	EXPECT_EQ(Text(message.bytes), "abcdefghi");
	EXPECT_TRUE(message.text);
}

TEST_F(WebSocketTest, PingIsAnswered) {
	if (!TestPlatform::HasSockets()) {
		GTEST_SKIP() << "the test server needs sockets";
	}
	EchoServer server(Mode::PingFirst);
	Watch watch;
	std::unique_ptr<WebSocket> socket = WebSocket::Connect(server.URL());
	socket->SetCallback(watch.Callback());
	ASSERT_TRUE(WaitFor([&] { return watch.opened == 1; })) << socket->GetError();
	EXPECT_TRUE(WaitFor([&] { return server.pongs.load() == 1; }));
	EXPECT_EQ(watch.messages, 0u);
}

TEST_F(WebSocketTest, ServerCloseReachesOnClosed) {
	if (!TestPlatform::HasSockets()) {
		GTEST_SKIP() << "the test server needs sockets";
	}
	EchoServer server(Mode::CloseFirst);
	Watch watch;
	std::unique_ptr<WebSocket> socket = WebSocket::Connect(server.URL());
	socket->SetCallback(watch.Callback());
	ASSERT_TRUE(WaitFor([&] { return watch.closed == 1; })) << socket->GetError();
	EXPECT_EQ(socket->GetState(), SocketState::Closed);
	EXPECT_EQ(socket->GetCloseCode(), 4001);
	EXPECT_EQ(socket->GetCloseReason(), "bye");
	EXPECT_TRUE(WaitFor([&] { return server.clientCloseCode.load() == 4001; }));
}

TEST_F(WebSocketTest, RefusedUpgradeFails) {
	if (!TestPlatform::HasSockets()) {
		GTEST_SKIP() << "the test server needs sockets";
	}
	EchoServer server(Mode::Refuse);
	Watch watch;
	std::unique_ptr<WebSocket> socket = WebSocket::Connect(server.URL());
	socket->SetCallback(watch.Callback());
	ASSERT_TRUE(WaitFor([&] { return watch.failed == 1; }));
	EXPECT_EQ(watch.opened, 0u);
	EXPECT_NE(socket->GetError().find("refused"), str::npos) << socket->GetError();
}

TEST_F(WebSocketTest, DestroyedSocketGetsNoEvent) {
	if (!TestPlatform::HasSockets()) {
		GTEST_SKIP() << "the test server needs sockets";
	}
	EchoServer server(Mode::Echo);
	Watch watch;
	std::unique_ptr<WebSocket> socket = WebSocket::Connect(server.URL());
	socket->SetCallback(watch.Callback());
	ASSERT_TRUE(WaitFor([&] { return watch.opened == 1; })) << socket->GetError();
	EXPECT_TRUE(socket->SendText("late"));
	socket.reset();
	EXPECT_TRUE(WaitFor([&] { return server.clientCloseCode.load() == 1000; }));
	WaitFor([] { return false; }, 0.2);
	EXPECT_EQ(watch.messages, 0u);
	EXPECT_EQ(watch.closed, 0u);
}

TEST_F(WebSocketTest, OversizedMessageFails) {
	if (!TestPlatform::HasSockets()) {
		GTEST_SKIP() << "the test server needs sockets";
	}
	EchoServer server(Mode::Oversized);
	Watch watch;
	std::unique_ptr<WebSocket> socket = WebSocket::Connect(server.URL());
	socket->SetCallback(watch.Callback());
	ASSERT_TRUE(WaitFor([&] { return watch.failed == 1; })) << socket->GetError();
	EXPECT_NE(socket->GetError().find("16 MiB"), str::npos) << socket->GetError();
	EXPECT_EQ(watch.messages, 0u);
}

TEST_F(WebSocketTest, BadURLFails) {
	Watch watch;
	std::unique_ptr<WebSocket> socket = WebSocket::Connect("http://127.0.0.1/socket");
	socket->SetCallback(watch.Callback());
	ASSERT_TRUE(WaitFor([&] { return watch.failed == 1; }));
	EXPECT_NE(socket->GetError().find("ws://"), str::npos) << socket->GetError();
	EXPECT_FALSE(socket->SendText("x"));
}
