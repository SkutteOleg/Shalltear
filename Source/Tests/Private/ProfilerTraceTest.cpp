#include "TestsPCH.h"

#include "Shalltear/Core/Profiler.h"

#include "ProfilerInternal.h"

#include <string>
#include <vector>

using namespace Shalltear;

namespace {

	bool _systemTracing = false;
	std::vector<std::string> _sections;

	bool IsTracing() {
		return _systemTracing;
	}

	void BeginSection(const char* name) {
		_sections.emplace_back(name);
	}

	void EndSection() {
		_sections.emplace_back("end");
	}

	constexpr ProfilerInternal::TraceBackend FakeTrace{&IsTracing, &BeginSection, &EndSection};

	class ProfilerTraceTest : public ::testing::Test {
	protected:
		void SetUp() override {
			_systemTracing = false;
			_sections.clear();
			ProfilerInternal::SetTraceBackend(&FakeTrace);
			ProfilerInternal::RefreshTracing();
		}

		void TearDown() override {
			ProfilerInternal::SetTraceBackend(nullptr);
			ProfilerInternal::RefreshTracing();
		}

		static void RunZones() {
			Profiler::ScopedZone outer(Profiler::RegisterSite("Trace.Outer"));
			Profiler::ScopedZone inner(Profiler::RegisterSite("Trace.Inner"));
		}
	};

} // namespace

TEST_F(ProfilerTraceTest, ZonesEmitSectionsWhileTracing) {
	_systemTracing = true;
	ProfilerInternal::RefreshTracing();
	RunZones();
	const std::vector<std::string> nested{"Trace.Outer", "Trace.Inner", "end", "end"};
	EXPECT_EQ(_sections, nested);

	_sections.clear();
	_systemTracing = false;
	RunZones();
	EXPECT_EQ(_sections, nested);
}

TEST_F(ProfilerTraceTest, NoSectionWhenNot) {
	RunZones();
	EXPECT_TRUE(_sections.empty());

	_systemTracing = true;
	RunZones();
	EXPECT_TRUE(_sections.empty());

	ProfilerInternal::RefreshTracing();
	RunZones();
	EXPECT_EQ(_sections.size(), 4u);
}

TEST_F(ProfilerTraceTest, SectionEndsAfterTracingStops) {
	_systemTracing = true;
	ProfilerInternal::RefreshTracing();
	{
		Profiler::ScopedZone zone(Profiler::RegisterSite("Trace.Outer"));
		_systemTracing = false;
		ProfilerInternal::RefreshTracing();
		Profiler::ScopedZone inner(Profiler::RegisterSite("Trace.Inner"));
	}
	const std::vector<std::string> closed{"Trace.Outer", "end"};
	EXPECT_EQ(_sections, closed);
}
