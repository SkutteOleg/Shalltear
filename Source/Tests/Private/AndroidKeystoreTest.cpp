#include "TestsPCH.h"

#include "Shalltear/Editor/BuildProfile.h"
#include "Shalltear/Editor/ChildProcess.h"

#include "Android/AndroidKeyFlow.h"
#include "Android/AndroidKeystore.h"
#include "Android/AndroidSigning.h"
#include "Targets/AndroidTarget.h"
#include "TestPlatform.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

using namespace Shalltear;

namespace {

	namespace fs = std::filesystem;

	using Bytes = std::vector<u8>;

	Bytes Tlv(u8 tag, const Bytes& content) {
		Bytes out{tag};
		const size_t size = content.size();
		if (size < 0x80) {
			out.push_back(static_cast<u8>(size));
		} else if (size < 0x100) {
			out.push_back(0x81);
			out.push_back(static_cast<u8>(size));
		} else {
			out.push_back(0x82);
			out.push_back(static_cast<u8>(size >> 8));
			out.push_back(static_cast<u8>(size));
		}
		out.insert(out.end(), content.begin(), content.end());
		return out;
	}

	Bytes Cat(std::initializer_list<Bytes> parts) {
		Bytes out;
		for (const Bytes& part : parts) {
			out.insert(out.end(), part.begin(), part.end());
		}
		return out;
	}

	Bytes Oid(std::initializer_list<u8> tail) {
		Bytes content{0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x01};
		content.insert(content.end(), tail.begin(), tail.end());
		return Tlv(0x06, content);
	}

	Bytes Bmp(std::string_view ascii) {
		Bytes content;
		for (char c : ascii) {
			content.push_back(0);
			content.push_back(static_cast<u8>(c));
		}
		return Tlv(0x1E, content);
	}

	Bytes KeyBag(std::string_view alias) {
		const Bytes friendly = Tlv(0x30, Cat({Oid({0x09, 0x14}), Tlv(0x31, Bmp(alias))}));
		return Tlv(0x30, Cat({Oid({0x0C, 0x0A, 0x01, 0x02}), Tlv(0xA0, Tlv(0x30, {})), Tlv(0x31, friendly)}));
	}

	Bytes DataInfo(const Bytes& bags) {
		return Tlv(0x30, Cat({Oid({0x07, 0x01}), Tlv(0xA0, Tlv(0x04, Tlv(0x30, bags)))}));
	}

	Bytes EncryptedInfo() {
		return Tlv(0x30, Cat({Oid({0x07, 0x06}), Tlv(0xA0, Tlv(0x30, {}))}));
	}

	Bytes Pfx(std::initializer_list<Bytes> infos) {
		const Bytes authSafe = Tlv(0x30, Cat(infos));
		return Tlv(0x30, Cat({Tlv(0x02, {0x03}), Tlv(0x30, Cat({Oid({0x07, 0x01}), Tlv(0xA0, Tlv(0x04, authSafe))}))}));
	}

	void Put(Bytes& out, u64 value, u32 width) {
		for (u32 index = width; index > 0; --index) {
			out.push_back(static_cast<u8>(value >> (8 * (index - 1))));
		}
	}

	void PutUTF(Bytes& out, std::string_view text) {
		Put(out, text.size(), 2);
		out.insert(out.end(), text.begin(), text.end());
	}

	Bytes Jks() {
		Bytes out;
		Put(out, 0xFEEDFEED, 4);
		Put(out, 2, 4);
		Put(out, 2, 4);
		Put(out, 1, 4);
		PutUTF(out, "legacy");
		Put(out, 0, 8);
		Put(out, 3, 4);
		out.insert(out.end(), {1, 2, 3});
		Put(out, 1, 4);
		PutUTF(out, "X.509");
		Put(out, 2, 4);
		out.insert(out.end(), {4, 5});
		Put(out, 2, 4);
		PutUTF(out, "trusted");
		Put(out, 0, 8);
		PutUTF(out, "X.509");
		Put(out, 1, 4);
		out.push_back(6);
		out.insert(out.end(), 20, 0);
		return out;
	}

	fs::path MakeRoot(const char* label) {
		static std::atomic<u64> counter{0};
		const u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
		const fs::path root = fs::temp_directory_path() / (std::string("shalltear_") + label + "_" + std::to_string(stamp) + "_" + std::to_string(counter.fetch_add(1)));
		fs::create_directories(root);
		return root;
	}

	str ReadFile(const fs::path& path) {
		std::ifstream stream(path, std::ios::binary);
		return str((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
	}

	bool RunWith(const AndroidSigning::Command& command, const str& directory, str& output) {
		ChildProcess child;
		if (!child.Start(command.commandLine, directory, command.variables)) {
			return false;
		}
		i32 exitCode = -1;
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(120);
		while (!child.TryFinish(exitCode) && std::chrono::steady_clock::now() < deadline) {
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
		}
		Vector<str> lines;
		child.DrainLines(lines);
		for (const str& line : lines) {
			output += line + "\n";
		}
		return exitCode == 0;
	}

	ResolvedSetting Make(const char* key, const char* value) {
		ResolvedSetting setting;
		setting.key = key;
		setting.value = value;
		setting.rawValue = value;
		return setting;
	}

	class AndroidKeystoreToolTest : public ::testing::Test {
	protected:
		fs::path _root;
		AndroidTools _tools;

		void SetUp() override {
			_tools = AndroidTools::Locate();
			std::error_code ec;
			if (!fs::is_regular_file(fs::path(_tools.keytool), ec)) {
				GTEST_SKIP() << "Android tools are missing (keytool)";
			}
			_root = MakeRoot("androidkeystore");
		}

		void TearDown() override {
			AndroidKeyFlow::Shutdown();
			std::error_code ec;
			if (!_root.empty()) {
				fs::remove_all(_root, ec);
			}
		}

		AndroidKeystore::CreateDesc Desc(const fs::path& file) const {
			AndroidKeystore::CreateDesc desc;
			desc.keystore = file.generic_string();
			desc.alias = "Upload";
			desc.password = "pw-create-8Kd";
			desc.ownerName = "Ada Pocket";
			desc.organization = "Pocket, Inc.";
			return desc;
		}
	};

} // anonymous namespace

TEST(AndroidKeystoreTest, ReadsKeyBagAliasesOfPKCS12) {
	const Bytes bytes = Pfx({DataInfo(Cat({KeyBag("Upload"), KeyBag("second")}))});
	AndroidKeystore::Contents contents;
	str error;
	ASSERT_TRUE(AndroidKeystore::ReadAliases(bytes, contents, error)) << error;
	EXPECT_EQ(contents.format, AndroidKeystore::Format::PKCS12);
	EXPECT_TRUE(contents.complete);
	ASSERT_EQ(contents.aliases.size(), 2u);
	EXPECT_EQ(contents.aliases[0], "Upload");
	EXPECT_EQ(contents.aliases[1], "second");
	EXPECT_TRUE(AndroidKeystore::HasAlias(contents, "upload"));
	EXPECT_FALSE(AndroidKeystore::HasAlias(contents, "uploads"));
}

TEST(AndroidKeystoreTest, EncryptedPartLeavesTheListOpen) {
	const Bytes bytes = Pfx({EncryptedInfo(), DataInfo(KeyBag("upload"))});
	AndroidKeystore::Contents contents;
	str error;
	ASSERT_TRUE(AndroidKeystore::ReadAliases(bytes, contents, error)) << error;
	EXPECT_FALSE(contents.complete);
	ASSERT_EQ(contents.aliases.size(), 1u);
	EXPECT_EQ(contents.aliases[0], "upload");
}

TEST(AndroidKeystoreTest, ReadsJavaKeyStoreAliases) {
	const Bytes bytes = Jks();
	AndroidKeystore::Contents contents;
	str error;
	ASSERT_TRUE(AndroidKeystore::ReadAliases(bytes, contents, error)) << error;
	EXPECT_EQ(contents.format, AndroidKeystore::Format::JavaKeyStore);
	EXPECT_TRUE(contents.complete);
	ASSERT_EQ(contents.aliases.size(), 1u);
	EXPECT_EQ(contents.aliases[0], "legacy");

	const Bytes cut(bytes.begin(), bytes.begin() + 30);
	EXPECT_FALSE(AndroidKeystore::ReadAliases(cut, contents, error));
}

TEST(AndroidKeystoreTest, GarbageIsNoKeystore) {
	const std::string text = "not a keystore at all";
	const Bytes bytes(text.begin(), text.end());
	AndroidKeystore::Contents contents;
	str error;
	EXPECT_FALSE(AndroidKeystore::ReadAliases(bytes, contents, error));
	EXPECT_FALSE(error.empty());
	EXPECT_EQ(contents.format, AndroidKeystore::Format::Unknown);
	EXPECT_FALSE(AndroidKeystore::ReadAliasesFromFile("no/such/file.keystore", contents, error));
}

TEST(AndroidKeystoreTest, CreateDescIsChecked) {
	const fs::path root = MakeRoot("androidkeystoredesc");
	AndroidKeystore::CreateDesc desc;
	desc.keystore = (root / "upload.keystore").generic_string();
	desc.alias = "upload";
	desc.password = "secret1";
	desc.ownerName = "Ada";
	EXPECT_EQ(AndroidKeystore::CheckCreateDesc(desc, "secret1"), "");
	EXPECT_EQ(AndroidKeystore::CheckCreateDesc(desc, "secret2"), "The 2 passwords differ.");
	AndroidKeystore::CreateDesc shortPassword = desc;
	shortPassword.password = "abc";
	EXPECT_NE(AndroidKeystore::CheckCreateDesc(shortPassword, "abc").find("6 or more characters"), str::npos);
	AndroidKeystore::CreateDesc noAlias = desc;
	noAlias.alias = " ";
	EXPECT_EQ(AndroidKeystore::CheckCreateDesc(noAlias, "secret1"), "Enter an alias for the key.");
	AndroidKeystore::CreateDesc forever = desc;
	forever.validityYears = 0;
	EXPECT_NE(AndroidKeystore::CheckCreateDesc(forever, "secret1").find("1 to 100 years"), str::npos);
	AndroidKeystore::CreateDesc nobody = desc;
	nobody.ownerName.clear();
	EXPECT_NE(AndroidKeystore::CheckCreateDesc(nobody, "secret1").find("owner's name"), str::npos);
	std::ofstream(root / "upload.keystore") << "taken";
	EXPECT_NE(AndroidKeystore::CheckCreateDesc(desc, "secret1").find("already exists"), str::npos);
	std::error_code ec;
	fs::remove_all(root, ec);
}

TEST(AndroidKeystoreTest, DistinguishedNameIsEscaped) {
	EXPECT_EQ(AndroidKeystore::MakeDistinguishedName("Ada, Jr.", "Pocket+Co"), "CN=Ada\\, Jr., O=Pocket\\+Co");
	EXPECT_EQ(AndroidKeystore::MakeDistinguishedName(" Ada ", " "), "CN=Ada");
}

TEST_F(AndroidKeystoreToolTest, CreatedKeyIsFoundByAlias) {
	const AndroidKeystore::CreateDesc desc = Desc(_root / "upload.keystore");
	ASSERT_EQ(AndroidKeystore::CheckCreateDesc(desc, desc.password), "");
	const AndroidSigning::Command create = AndroidKeystore::MakeCreateCommand(_tools, desc);
	EXPECT_EQ(create.commandLine.find(desc.password), str::npos);
	str output;
	ASSERT_TRUE(RunWith(create, _root.generic_string(), output)) << output;

	AndroidKeystore::Contents contents;
	str error;
	ASSERT_TRUE(AndroidKeystore::ReadAliasesFromFile(desc.keystore, contents, error)) << error;
	EXPECT_EQ(contents.format, AndroidKeystore::Format::PKCS12);
	EXPECT_TRUE(AndroidKeystore::HasAlias(contents, "upload")) << contents.aliases.size();
	EXPECT_EQ(ReadFile(desc.keystore).find(desc.password), str::npos);

	AndroidSigning::Command legacy;
	const str store = AndroidSigning::MakeVariableName();
	const str key = AndroidSigning::MakeVariableName();
	legacy.commandLine = QuoteCommandArgument(_tools.keytool) + " -genkeypair -noprompt -storetype JKS -keystore " +
						 QuoteCommandArgument((_root / "old.jks").generic_string()) +
						 " -alias legacy -keyalg RSA -keysize 2048 -validity 400 -dname CN=Old -storepass:env " + store + " -keypass:env " + key;
	legacy.variables.push_back(ChildVariable{store, "store-pw-1"});
	legacy.variables.push_back(ChildVariable{key, "key-pw-22"});
	output.clear();
	ASSERT_TRUE(RunWith(legacy, _root.generic_string(), output)) << output;
	ASSERT_TRUE(AndroidKeystore::ReadAliasesFromFile((_root / "old.jks").generic_string(), contents, error)) << error;
	EXPECT_EQ(contents.format, AndroidKeystore::Format::JavaKeyStore);
	EXPECT_TRUE(contents.complete);
	EXPECT_TRUE(AndroidKeystore::HasAlias(contents, "legacy"));
}

TEST_F(AndroidKeystoreToolTest, CreateKeystoreSetsTheProfile) {
	const fs::path project = _root / "Game";
	fs::create_directories(project);
	std::ofstream(project / "Project.ini") << "[Project]\nname = Pocket\n";
	BuildProfile profile;
	profile.name = "Phone";
	profile.target = str(AndroidTarget::Id);
	ASSERT_TRUE(BuildProfileOps::SaveProfile(BuildProfileOps::GetProfilePath(project.generic_string(), "Phone"), profile));

	AndroidKeystore::CreateDesc desc = Desc(project / "Android" / "upload.keystore");
	desc.alias = "upload";
	str error;
	ASSERT_TRUE(AndroidKeyFlow::StartCreate(project.generic_string(), "Phone", desc, error)) << error;
	EXPECT_FALSE(AndroidKeyFlow::StartCreate(project.generic_string(), "Phone", desc, error));
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(120);
	while (AndroidKeyFlow::IsBusy() && std::chrono::steady_clock::now() < deadline) {
		AndroidKeyFlow::Pump();
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}
	ASSERT_FALSE(AndroidKeyFlow::IsBusy());
	EXPECT_EQ(AndroidKeyFlow::GetLastError(), "");

	BuildProfile stored;
	ASSERT_TRUE(BuildProfileOps::LoadProfile(BuildProfileOps::GetProfilePath(project.generic_string(), "Phone"), stored));
	EXPECT_EQ(stored.GetString("keystore"), "Android/upload.keystore");
	EXPECT_EQ(stored.GetString("keyAlias"), "upload");
	EXPECT_EQ(ReadFile(BuildProfileOps::GetProfilePath(project.generic_string(), "Phone")).find(desc.password), str::npos);

	ResolvedProfile resolved;
	resolved.name = "Phone";
	resolved.settings.push_back(Make("keystore", "Android/upload.keystore"));
	resolved.settings.push_back(Make("keyAlias", "upload"));
	EXPECT_EQ(AndroidSigning::GetPasswordSource(project.generic_string(), resolved), AndroidSigning::PasswordSource::Remembered);
	AndroidSigning::Key key;
	ASSERT_TRUE(AndroidSigning::ResolveKey(project.generic_string(), resolved, key, error)) << error;
	EXPECT_EQ(key.storePassword, desc.password);
	EXPECT_EQ(key.keyPassword, desc.password);

	AndroidKeyFlow::Shutdown();
	EXPECT_EQ(AndroidSigning::GetPasswordSource(project.generic_string(), resolved), AndroidSigning::PasswordSource::Missing);
	EXPECT_FALSE(AndroidSigning::ResolveKey(project.generic_string(), resolved, key, error));
	EXPECT_NE(error.find("needs its password"), str::npos) << error;
}
