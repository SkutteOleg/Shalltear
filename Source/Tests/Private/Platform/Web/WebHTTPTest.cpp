#include "TestsPCH.h"

#include "DeviceLossHarness.h"
#include "TestPlatform.h"

#include "Shalltear/Network/HTTP.h"
#include "Shalltear/Network/Socket.h"

#include <chrono>
#include <thread>

using namespace Shalltear;
using namespace Shalltear::Net;

namespace {

	template <typename Done>
	bool WaitFor(Done done, f64 seconds = 15.0) {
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

	HTTP::Response Fetch(HTTP::Request request, HTTP::ProgressCallback progress = {}) {
		HTTP::Response result;
		bool done = false;
		HTTP::Send(
			std::move(request),
			[&](const HTTP::Response& response) {
				result = response;
				done = true;
			},
			std::move(progress));
		EXPECT_TRUE(WaitFor([&] { return done; }));
		return result;
	}

	str Route(std::string_view path) {
		return TestPlatform::PageOrigin() + str(path);
	}

	str Text(const Vector<u8>& bytes) {
		return str(reinterpret_cast<const char*>(bytes.data()), bytes.size());
	}

} // anonymous namespace

TEST(WebHTTPTest, GetReturnsBodyAndStatus) {
	ASSERT_TRUE(HTTP::IsAvailable());
	HTTP::Request request;
	request.url = Route("/test/echo?status=201&body=hello");
	HTTP::Response response = Fetch(request);
	ASSERT_EQ(response.result, HTTP::Result::Ok) << response.error;
	EXPECT_EQ(response.status, 201u);
	EXPECT_EQ(Text(response.body), "hello");
	EXPECT_EQ(response.FindHeader("X-Echo-Method"), "GET");
	EXPECT_EQ(response.url, request.url);

	request.method = HTTP::Method::Post;
	request.url = Route("/test/echo");
	const std::string_view posted = "posted body";
	request.body.assign(posted.begin(), posted.end());
	response = Fetch(request);
	ASSERT_EQ(response.result, HTTP::Result::Ok) << response.error;
	EXPECT_EQ(response.status, 200u);
	EXPECT_EQ(Text(response.body), posted);
	EXPECT_EQ(response.FindHeader("x-echo-method"), "POST");
}

TEST(WebHTTPTest, BodyArrivesInChunks) {
	HTTP::Request request;
	request.url = Route("/test/slow?chunks=4&bytes=65536&delay=40");
	u32 progress = 0;
	u64 last = 0;
	const HTTP::Response response = Fetch(request, [&](u64 received, u64) {
		++progress;
		last = received;
	});
	ASSERT_EQ(response.result, HTTP::Result::Ok) << response.error;
	ASSERT_EQ(response.body.size(), 4u * 65536u);
	EXPECT_EQ(response.body[0], 'a');
	EXPECT_EQ(response.body[65536], 'b');
	EXPECT_EQ(response.body[3 * 65536], 'd');
	EXPECT_GE(progress, 3u);
	EXPECT_EQ(last, 4u * 65536u);
}

TEST(WebHTTPTest, CancelStopsTheTransfer) {
	HTTP::Request request;
	request.url = Route("/test/slow?chunks=200&bytes=1024&delay=50");
	HTTP::RequestId id = 0;
	bool cancelled = false;
	bool done = false;
	HTTP::Response result;
	const auto start = std::chrono::steady_clock::now();
	id = HTTP::Send(
		request,
		[&](const HTTP::Response& response) {
			result = response;
			done = true;
		},
		[&](u64 received, u64) {
			if (received > 0 && !cancelled) {
				cancelled = true;
				HTTP::Cancel(id);
			}
		});
	ASSERT_TRUE(WaitFor([&] { return done; }, 8.0));
	EXPECT_TRUE(cancelled);
	EXPECT_EQ(result.result, HTTP::Result::Cancelled) << result.error;
	EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds(4));
}

TEST(WebHTTPTest, ReservedHeaderIsDropped) {
	DeviceLossTest::ScopedLog log;
	HTTP::Request request;
	request.url = Route("/test/echo");
	request.headers.push_back({"User-Agent", "ShalltearBot"});
	request.headers.push_back({"X-Custom", "kept"});
	const HTTP::Response response = Fetch(request);
	ASSERT_EQ(response.result, HTTP::Result::Ok) << response.error;
	EXPECT_NE(response.FindHeader("X-Echo-User-Agent"), "ShalltearBot");
	EXPECT_EQ(response.FindHeader("X-Echo-X-Custom"), "kept");
	EXPECT_NE(log.Delivered().Joined().find("User-Agent not sent"), str::npos) << log.Delivered().Joined();
}
