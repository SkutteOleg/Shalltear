#include "TestsPCH.h"

#ifndef SHALLTEAR_SHARED

#include "AudioOfflineMixer.h"
#include "Platform/FloatEnvironment.h"
#include "TestPlatform.h"

using namespace AudioTesting;

namespace {

	class FloatEnvironmentTest : public ::testing::Test {
	protected:
		void SetUp() override {
			if (!TestPlatform::FlushesDenormals()) {
				GTEST_SKIP() << "no float control register on this CPU";
			}
		}
	};

} // anonymous namespace

TEST_F(FloatEnvironmentTest, FlushMakesDenormalsZero) {
	ASSERT_TRUE(KeepsDenormals());
	const u32 saved = FloatEnvironment::FlushDenormals();
	const bool kept = KeepsDenormals();
	FloatEnvironment::Restore(saved);
	EXPECT_FALSE(kept);
}

TEST_F(FloatEnvironmentTest, RestorePutsThemBack) {
	const u32 saved = FloatEnvironment::FlushDenormals();
	FloatEnvironment::Restore(saved);
	EXPECT_TRUE(KeepsDenormals());
}

TEST_F(FloatEnvironmentTest, NestedFlushRestoresOuterState) {
	const u32 outer = FloatEnvironment::FlushDenormals();
	const u32 inner = FloatEnvironment::FlushDenormals();
	FloatEnvironment::Restore(inner);
	const bool keptInside = KeepsDenormals();
	FloatEnvironment::Restore(outer);
	EXPECT_FALSE(keptInside);
	EXPECT_TRUE(KeepsDenormals());
}

#endif
