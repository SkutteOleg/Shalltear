#include "TestsPCH.h"

#include "Checkout.h"

#include "UI/SystemFontFallback.h"
#include "UI/TextClusters.h"

#include "Shalltear/Core/Application.h"
#include "Shalltear/Network/HTTP.h"
#include "Shalltear/Network/Socket.h"
#include "Shalltear/Network/TLS.h"

#include <chrono>
#include <fstream>
#include <functional>
#include <thread>

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_COLOR_H

#include <jni.h>

using namespace Shalltear;
using namespace Shalltear::Net;

namespace {

	bool WaitFor(const std::function<bool()>& done) {
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
		while (!done()) {
			if (std::chrono::steady_clock::now() > deadline) {
				return false;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
		return true;
	}

	class AndroidTLSTest : public ::testing::Test {
	protected:
		void SetUp() override {
			if (!Application::GetNativeHandle().javaVM) {
				GTEST_SKIP() << "no activity (run with android_run.py --package)";
			}
			if (!TLSStream::IsAvailable()) {
				GTEST_SKIP() << "Network.dex isn't in this package";
			}
			const std::filesystem::path file = Checkout::Find("Source/Tests/Fixtures/Network/localhost.p12");
			ASSERT_FALSE(file.empty());
			std::ifstream stream(file, std::ios::binary);
			const std::vector<u8> pfx{std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
			str error;
			_identity = TLSIdentity::FromPKCS12(pfx, "shalltear", &error);
			ASSERT_NE(_identity, nullptr) << error;
			_listener = TCPListener::Listen(Address::Loopback(0), &error);
			ASSERT_NE(_listener, nullptr) << error;
		}

		void Open(std::string_view host, TLSOptions options) {
			_client = TLSStream::Connect(host, _listener->GetPort(), std::move(options));
			WaitFor([&] {
				if (!_server) {
					if (std::unique_ptr<TCPSocket> socket = _listener->Accept()) {
						_server = TLSStream::Accept(std::move(socket), _identity);
					}
				}
				const SocketState client = _client->GetState();
				const SocketState server = _server ? _server->GetState() : SocketState::Connecting;
				return client != SocketState::Connecting && (server != SocketState::Connecting || client == SocketState::Failed);
			});
		}

		std::shared_ptr<TLSIdentity> _identity;
		std::unique_ptr<TCPListener> _listener;
		std::unique_ptr<TLSStream> _client;
		std::unique_ptr<TLSStream> _server;
	};

	bool CanLoadNetworkClass() {
		const NativeApplicationHandle handle = Application::GetNativeHandle();
		auto* vm = static_cast<JavaVM*>(handle.javaVM);
		JNIEnv* env = nullptr;
		if (!vm || vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK) {
			return false;
		}
		auto* loader = static_cast<jobject>(handle.classLoader);
		jclass loaderClass = env->GetObjectClass(loader);
		const jmethodID loadClass = env->GetMethodID(loaderClass, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;");
		jstring name = env->NewStringUTF("dev.shalltear.network.NetworkBridge");
		jobject loaded = env->CallObjectMethod(loader, loadClass, name);
		const bool found = !env->ExceptionCheck() && loaded;
		env->ExceptionClear();
		env->DeleteLocalRef(loaded);
		env->DeleteLocalRef(name);
		env->DeleteLocalRef(loaderClass);
		return found;
	}

} // namespace

TEST_F(AndroidTLSTest, PinnedSelfSignedPeerConnects) {
	TLSOptions options;
	options.serverName = "localhost";
	options.pinnedCertificate = _identity->GetCertificateHash();
	Open("127.0.0.1", options);
	ASSERT_NE(_server, nullptr);
	ASSERT_EQ(_client->GetState(), SocketState::Open) << _client->GetError();
	ASSERT_EQ(_server->GetState(), SocketState::Open) << _server->GetError();
	CertificateHash presented{};
	ASSERT_TRUE(_client->GetPeerCertificateHash(presented));
	EXPECT_EQ(presented, _identity->GetCertificateHash());

	const str payload = "hello server";
	ASSERT_EQ(_client->Send({reinterpret_cast<const u8*>(payload.data()), payload.size()}), payload.size());
	str got;
	u8 buffer[256];
	EXPECT_TRUE(WaitFor([&] {
		for (size_t read = _server->Receive(buffer); read > 0; read = _server->Receive(buffer)) {
			got.append(reinterpret_cast<const char*>(buffer), read);
		}
		return got.size() >= payload.size();
	}));
	EXPECT_EQ(got, payload);
}

TEST_F(AndroidTLSTest, UntrustedAuthorityIsRefused) {
	TLSOptions options;
	options.serverName = "localhost";
	Open("127.0.0.1", options);
	EXPECT_EQ(_client->GetState(), SocketState::Failed);
	EXPECT_NE(_client->GetError().find("certificate rejected"), str::npos) << _client->GetError();
}

TEST_F(AndroidTLSTest, WrongHostNameIsRefused) {
	TLSOptions options;
	options.serverName = "wrong.example";
	Open("127.0.0.1", options);
	EXPECT_EQ(_client->GetState(), SocketState::Failed);
	EXPECT_NE(_client->GetError().find("isn't for wrong.example"), str::npos) << _client->GetError();
}

TEST(AndroidDexTest, PackageWithoutNetworkHasNoNetworkClass) {
	if (!Application::GetNativeHandle().javaVM) {
		GTEST_SKIP() << "no activity (run with android_run.py --package)";
	}
	if (CanLoadNetworkClass()) {
		GTEST_SKIP() << "Network.dex is in this package (run with --no-network-dex)";
	}
	EXPECT_FALSE(HTTP::IsAvailable());
	EXPECT_FALSE(TLSStream::IsAvailable());
}

TEST(AndroidFontFallbackTest, FindsAFontForHan) {
	if (!Application::GetNativeHandle().javaVM) {
		GTEST_SKIP() << "no activity (run with android_run.py --package)";
	}
	UI::SystemFontFallback fallback;
	const UI::SystemFontFile* found = fallback.Find(0x6C34, 400, false);
	ASSERT_NE(found, nullptr);
	EXPECT_NE(found->data, nullptr);
	EXPECT_GT(found->size, 1024u);
	EXPECT_EQ(fallback.Find(0x6C34, 400, false), found);
}

TEST(AndroidFontFallbackTest, EmojiQueryFindsColorFace) {
	if (!Application::GetNativeHandle().javaVM) {
		GTEST_SKIP() << "no activity (run with android_run.py --package)";
	}
	UI::SystemFontFallback fallback;
	const UI::SystemFontFile* found = fallback.Find(0x1F600, 400, false, UI::EMOJI_SELECTOR);
	ASSERT_NE(found, nullptr);
	FT_Library library = nullptr;
	ASSERT_EQ(FT_Init_FreeType(&library), 0);
	FT_Face face = nullptr;
	const bool opened =
		FT_New_Memory_Face(library, found->data, static_cast<FT_Long>(found->size), static_cast<FT_Long>(found->faceIndex), &face) == 0;
	FT_LayerIterator iterator{};
	FT_UInt layer = 0;
	FT_UInt color = 0;
	const bool drawn = opened && FT_HAS_COLOR(face) &&
					   (face->num_fixed_sizes > 0 || FT_Get_Color_Glyph_Layer(face, FT_Get_Char_Index(face, 0x1F600), &layer, &color, &iterator));
	if (opened) {
		FT_Done_Face(face);
	}
	FT_Done_FreeType(library);
	EXPECT_TRUE(drawn);
}

TEST(AndroidFontFallbackTest, FindsNothingForANoncharacter) {
	if (!Application::GetNativeHandle().javaVM) {
		GTEST_SKIP() << "no activity (run with android_run.py --package)";
	}
	UI::SystemFontFallback fallback;
	EXPECT_EQ(fallback.Find(0x10FFFF, 400, false), nullptr);
	EXPECT_NE(fallback.Find('A', 700, true), nullptr);
}

TEST(AndroidFontFallbackTest, ProcessWithoutAnAppFindsNothing) {
	if (Application::GetNativeHandle().javaVM) {
		GTEST_SKIP() << "an app has the system font map (run without --package)";
	}
	UI::SystemFontFallback fallback;
	EXPECT_EQ(fallback.Find(0x6C34, 400, false), nullptr);
	EXPECT_EQ(fallback.Find('A', 400, false), nullptr);
}
