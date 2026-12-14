#include "TestsPCH.h"

#include "CookHarness.h"

#include "Shalltear/Core/Asset/PakFormat.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Editor/CookOps.h"

#include "Asset/PakReader.h"
#include "PackageStream.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>

using namespace Shalltear;

namespace {

	namespace fs = std::filesystem;

	class Xorshift {
	public:
		explicit Xorshift(u64 seed)
			: _state(seed) {}

		u64 Next() {
			_state ^= _state >> 12;
			_state ^= _state << 25;
			_state ^= _state >> 27;
			return _state * 0x2545F4914F6CDD1Dull;
		}

		u32 Next(u32 bound) { return static_cast<u32>(Next() % bound); }
	private:
		u64 _state;
	};

	Vector<u8> Bytes(Xorshift& random, size_t size, bool repeating) {
		Vector<u8> out{GetMemoryResource(MemTag::Editor)};
		out.resize(size);
		for (size_t i = 0; i < size; ++i) {
			out[i] = repeating ? static_cast<u8>((i / 64) % 7) : static_cast<u8>(random.Next());
		}
		return out;
	}

	Vector<u8> ReadAll(const fs::path& path) {
		std::ifstream file(path, std::ios::binary);
		Vector<u8> out{GetMemoryResource(MemTag::Editor)};
		out.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
		return out;
	}

	class PackageStreamTest : public ::testing::Test {
	protected:
		fs::path _root;

		void SetUp() override {
			static std::atomic<u64> counter{0};
			const u64 stamp = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
			_root = fs::temp_directory_path() / ("shalltear_stream_" + std::to_string(stamp) + "_" + std::to_string(counter.fetch_add(1)));
			fs::create_directories(_root);
		}

		void TearDown() override {
			std::error_code ec;
			fs::remove_all(_root, ec);
		}

		str PathOf(const char* name) const { return (_root / name).generic_string(); }

		static Vector<CookOps::PakAssetSource> Sources(u32 count, u64 seed) {
			Xorshift random(seed);
			Vector<CookOps::PakAssetSource> sources{GetMemoryResource(MemTag::Editor)};
			for (u32 i = 0; i < count; ++i) {
				CookOps::PakAssetSource source;
				source.guid = Guid(random.Next(), random.Next());
				source.typeNameHash = 0x2000 + (i % 5);
				source.recordVersion = static_cast<u16>(1 + (i % 5));
				source.layoutHash = 0xBEE000ull + (i % 5);
				source.name = std::format("project://Assets/Stream/asset_{}.bin", i);
				source.descriptor = Bytes(random, 1 + random.Next(200), false);
				if (i % 4 != 0) {
					const size_t size = i % 7 == 0 ? PAK_DEFAULT_PAGE_SIZE * 3 + random.Next(5000) : 1 + random.Next(9000);
					source.payload = Bytes(random, size, i % 2 == 0);
				}
				source.payloadAlignment = i % 2 == 0 ? 16 : 4096;
				source.residency = static_cast<PakResidency>(i % 3);
				sources.push_back(std::move(source));
			}
			std::sort(sources.begin(), sources.end(), [](const CookOps::PakAssetSource& a, const CookOps::PakAssetSource& b) { return a.guid < b.guid; });
			for (size_t i = 2; i < sources.size(); ++i) {
				sources[i].dependencies.push_back(sources[i - 2].guid);
			}
			return sources;
		}

		static bool Stream(const Vector<CookOps::PakAssetSource>& sources, const CookOps::PakWriteDesc& desc, const str& path, str& error,
						   CookOps::CookReport* report) {
			CookOps::PackageStream stream(desc, path);
			for (const CookOps::PakAssetSource& source : sources) {
				CookOps::PakAssetSource copy = source;
				if (!stream.Add(std::move(copy), error)) {
					return false;
				}
			}
			return stream.Finish({desc.strings.data(), desc.strings.size()}, error, report);
		}
	};

} // anonymous namespace

TEST_F(PackageStreamTest, FileMatchesBuiltPackage) {
	const Vector<CookOps::PakAssetSource> sources = Sources(120, 0x57AEA4ull);
	for (const CookOps::CookCompression compression : {CookOps::CookCompression::None, CookOps::CookCompression::LZ4, CookOps::CookCompression::LZ4HC}) {
		for (const bool names : {true, false}) {
			CookOps::PakWriteDesc desc;
			desc.targetId = 3;
			desc.compression = compression;
			desc.shipDebugNames = names;
			desc.strings.push_back(str("_BaseColor"));
			desc.strings.push_back(str("_Roughness"));
			desc.documents.push_back({PakDocumentKind::BootManifest, str("{\"boot\": 1}")});
			Vector<u8> built{GetMemoryResource(MemTag::Editor)};
			CookOps::CookReport builtReport;
			str error;
			ASSERT_TRUE(CookOps::BuildPackage(sources, desc, built, error, &builtReport)) << error;
			const str path = PathOf("Streamed.slpak");
			CookOps::CookReport streamedReport;
			ASSERT_TRUE(Stream(sources, desc, path, error, &streamedReport)) << error;
			EXPECT_TRUE(CookHarness::BytesIdentical(built, ReadAll(path))) << static_cast<int>(compression) << " " << names;
			EXPECT_EQ(streamedReport.fileBytes, builtReport.fileBytes);
			EXPECT_EQ(streamedReport.payloadBytes, builtReport.payloadBytes);
			ASSERT_EQ(streamedReport.assets.size(), builtReport.assets.size());
			bool anyCompressed = false;
			for (size_t i = 0; i < builtReport.assets.size(); ++i) {
				EXPECT_EQ(streamedReport.assets[i].payloadRaw, builtReport.assets[i].payloadRaw);
				EXPECT_EQ(streamedReport.assets[i].payloadStored, builtReport.assets[i].payloadStored);
				EXPECT_EQ(streamedReport.assets[i].codec, builtReport.assets[i].codec);
				anyCompressed = anyCompressed || builtReport.assets[i].codec == static_cast<u8>(PakCodec::LZ4);
			}
			EXPECT_EQ(anyCompressed, compression != CookOps::CookCompression::None);
		}
	}
}

TEST_F(PackageStreamTest, OnlyOnePayloadInMemory) {
	const u32 count = 12;
	const size_t payloadSize = 2 * 1024 * 1024;
	Xorshift random(0x0BE11ull);
	Vector<Guid> guids{GetMemoryResource(MemTag::Editor)};
	for (u32 i = 0; i < count; ++i) {
		guids.push_back(Guid(random.Next(), random.Next()));
	}
	std::sort(guids.begin(), guids.end());
	const str path = PathOf("Large.slpak");
	i64 highest = 0;
	{
		CookOps::PakWriteDesc desc;
		desc.compression = CookOps::CookCompression::LZ4;
		CookOps::PackageStream stream(desc, path);
		const i64 before = static_cast<i64>(MemoryManager::GetBytesForTag(MemTag::Editor));
		str error;
		for (u32 i = 0; i < count; ++i) {
			CookOps::PakAssetSource source;
			source.guid = guids[i];
			source.typeNameHash = 0x3000;
			source.name = std::format("project://Assets/Large/asset_{}.bin", i);
			source.payload = Bytes(random, payloadSize, i % 2 == 0);
			source.residency = static_cast<PakResidency>(i % 3);
			ASSERT_TRUE(stream.Add(std::move(source), error)) << error;
			highest = std::max(highest, static_cast<i64>(MemoryManager::GetBytesForTag(MemTag::Editor)) - before);
		}
		CookOps::CookReport report;
		ASSERT_TRUE(stream.Finish({}, error, &report)) << error;
		EXPECT_GE(report.payloadBytes, static_cast<u64>(count) * payloadSize / 2);
	}
	EXPECT_LT(highest, static_cast<i64>(payloadSize / 4));
	PakReader reader;
	str error;
	ASSERT_TRUE(reader.Mount(Path(path), error)) << error;
	for (const Guid& guid : guids) {
		EXPECT_NE(reader.FindAsset(guid), PAK_INVALID_INDEX);
	}
	reader.Unmount();
	u32 files = 0;
	for (const fs::directory_entry& entry : fs::directory_iterator(_root)) {
		EXPECT_EQ(entry.path().filename().generic_string(), "Large.slpak");
		++files;
	}
	EXPECT_EQ(files, 1u);
}

TEST_F(PackageStreamTest, RefusesGuidsOutOfOrder) {
	CookOps::PackageStream stream(CookOps::PakWriteDesc{}, PathOf("Order.slpak"));
	CookOps::PakAssetSource first;
	first.guid = Guid(9, 9);
	first.name = "project://Assets/b.bin";
	CookOps::PakAssetSource twin;
	twin.guid = Guid(9, 9);
	twin.name = "project://Assets/c.bin";
	CookOps::PakAssetSource earlier;
	earlier.guid = Guid(1, 1);
	earlier.name = "project://Assets/a.bin";
	str error;
	ASSERT_TRUE(stream.Add(std::move(first), error)) << error;
	EXPECT_FALSE(stream.Add(std::move(twin), error));
	EXPECT_NE(error.find("share the Guid"), str::npos) << error;
	EXPECT_FALSE(stream.Add(std::move(earlier), error));
	EXPECT_NE(error.find("isn't in Guid order"), str::npos) << error;
}

TEST_F(PackageStreamTest, FailedFinishLeavesNoFile) {
	const str path = PathOf("Broken.slpak");
	{
		CookOps::PackageStream stream(CookOps::PakWriteDesc{}, path);
		CookOps::PakAssetSource source;
		source.guid = Guid(1, 2);
		source.name = "project://Assets/Broken.bin";
		source.payload.resize(10000, 7);
		source.dependencies.push_back(Guid(3, 4));
		str error;
		ASSERT_TRUE(stream.Add(std::move(source), error)) << error;
		EXPECT_FALSE(stream.Finish({}, error));
		EXPECT_NE(error.find("not in this package"), str::npos) << error;
	}
	for (const fs::directory_entry& entry : fs::directory_iterator(_root)) {
		ADD_FAILURE() << entry.path().generic_string();
	}
}

TEST_F(PackageStreamTest, FailedOpenLeavesPathAlone) {
	const fs::path taken = _root / "Taken.slpak";
	fs::create_directories(taken);
	{
		CookOps::PackageStream stream(CookOps::PakWriteDesc{}, taken.generic_string());
		CookOps::PakAssetSource source;
		source.guid = Guid(5, 6);
		source.name = "project://Assets/Taken.bin";
		source.payload.resize(5000, 3);
		str error;
		ASSERT_TRUE(stream.Add(std::move(source), error)) << error;
		EXPECT_FALSE(stream.Finish({}, error));
		EXPECT_NE(error.find("couldn't write"), str::npos) << error;
	}
	EXPECT_TRUE(fs::is_directory(taken));
	for (const fs::directory_entry& entry : fs::directory_iterator(_root)) {
		EXPECT_EQ(entry.path().filename().generic_string(), "Taken.slpak");
	}
}
