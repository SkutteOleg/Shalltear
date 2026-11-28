#include "TestsPCH.h"

#ifndef SHALLTEAR_SHARED

#include "AudioOfflineMixer.h"
#include "Platform/FloatEnvironment.h"

using namespace AudioTesting;

TEST(FloatEnvironmentTest, FlushMakesDenormalsZero) {
	ASSERT_TRUE(KeepsDenormals());
	const u32 saved = FloatEnvironment::FlushDenormals();
	const bool kept = KeepsDenormals();
	FloatEnvironment::Restore(saved);
	EXPECT_FALSE(kept);
}

TEST(FloatEnvironmentTest, RestorePutsThemBack) {
	const u32 saved = FloatEnvironment::FlushDenormals();
	FloatEnvironment::Restore(saved);
	EXPECT_TRUE(KeepsDenormals());
}

TEST(FloatEnvironmentTest, NestedFlushRestoresOuterState) {
	const u32 outer = FloatEnvironment::FlushDenormals();
	const u32 inner = FloatEnvironment::FlushDenormals();
	FloatEnvironment::Restore(inner);
	const bool keptInside = KeepsDenormals();
	FloatEnvironment::Restore(outer);
	EXPECT_FALSE(keptInside);
	EXPECT_TRUE(KeepsDenormals());
}

#endif
