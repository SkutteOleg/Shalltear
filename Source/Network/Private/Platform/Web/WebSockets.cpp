#include "SocketBackend.h"

namespace Shalltear::Net::SocketBackend {

	namespace {

		constexpr std::string_view NoSockets = "sockets aren't available on this platform";

	} // anonymous namespace

	bool Startup(str& error) {
		error = NoSockets;
		return false;
	}

	Handle Open(bool, bool, str& error) {
		error = NoSockets;
		return INVALID;
	}

	void Close(Handle) {
	}

	Result Connect(Handle, const Address&, str& error) {
		error = NoSockets;
		return Result::Error;
	}

	Result ConnectResult(Handle, str& error) {
		error = NoSockets;
		return Result::Error;
	}

	Result Send(Handle, std::span<const u8>, size_t& sent, str& error) {
		sent = 0;
		error = NoSockets;
		return Result::Error;
	}

	Result Receive(Handle, std::span<u8>, size_t& received, str& error) {
		received = 0;
		error = NoSockets;
		return Result::Error;
	}

	bool Bind(Handle, const Address&, str& error) {
		error = NoSockets;
		return false;
	}

	bool Listen(Handle, u32, str& error) {
		error = NoSockets;
		return false;
	}

	Result Accept(Handle, Handle& accepted, Address&, str& error) {
		accepted = INVALID;
		error = NoSockets;
		return Result::Error;
	}

	Result SendTo(Handle, const Address&, std::span<const u8>, str& error) {
		error = NoSockets;
		return Result::Error;
	}

	Result ReceiveFrom(Handle, std::span<u8>, size_t& received, Address&, str& error) {
		received = 0;
		error = NoSockets;
		return Result::Error;
	}

	bool LocalAddress(Handle, Address&) {
		return false;
	}

	bool PeerAddress(Handle, Address&) {
		return false;
	}

	void SetNoDelay(Handle, bool) {
	}

	void PollReadable(std::span<PollItem> items) {
		for (PollItem& item : items) {
			item.readable = false;
			item.failed = true;
		}
	}

	bool Resolve(std::string_view, u16, Vector<Address>&, str& error) {
		error = NoSockets;
		return false;
	}

} // namespace Shalltear::Net::SocketBackend
