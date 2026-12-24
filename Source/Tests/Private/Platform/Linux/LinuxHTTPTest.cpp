#include "TestsPCH.h"

#include "KeptHTTPServer.h"

#include "Shalltear/Network/HTTP.h"

#include <chrono>
#include <thread>

#if !defined(SHALLTEAR_SHARED)
#include "NetworkInternal.h"
#endif

using namespace Shalltear;
using namespace Shalltear::Net;

#if !defined(SHALLTEAR_SHARED)

namespace {

	template <typename Done>
	bool WaitFor(Done done) {
		const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(10);
		while (!done()) {
			if (std::chrono::steady_clock::now() > until) {
				return false;
			}
			Net::Dispatch();
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		return true;
	}

	HTTP::Result Fetch(const str& url) {
		HTTP::Request request;
		request.url = url;
		HTTP::Result result = HTTP::Result::Failed;
		bool done = false;
		HTTP::Send(std::move(request), [&](const HTTP::Response& response) {
			result = response.result;
			done = true;
		});
		EXPECT_TRUE(WaitFor([&] { return done; }));
		return result;
	}

} // anonymous namespace

TEST(LinuxHTTPTest, ShutdownClosesIdleConnections) {
	if (!HTTP::IsAvailable()) {
		GTEST_SKIP() << "libcurl not found";
	}
	KeptHTTPServer server;
	ASSERT_EQ(Fetch(server.URL("/hello")), HTTP::Result::Ok);
	ASSERT_EQ(Fetch(server.URL("/hello")), HTTP::Result::Ok);
	EXPECT_EQ(server.accepted, 1u);
	EXPECT_EQ(server.ended, 0u);
	Net::Workers::Shutdown();
	EXPECT_TRUE(WaitFor([&] { return server.ended == 1; }));
	EXPECT_EQ(Fetch(server.URL("/hello")), HTTP::Result::Ok);
	EXPECT_EQ(server.accepted, 2u);
}

#endif
