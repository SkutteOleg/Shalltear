#include "TestsPCH.h"

#include "Platform/Services.h"
#include "ProfilerInternal.h"

#include "Shalltear/Core/Profiler.h"

#include <emscripten/em_asm.h>

using namespace Shalltear;

namespace {

	bool Tracing() {
		return true;
	}

	constexpr ProfilerInternal::TraceBackend PageTrace{&Tracing, &Platform::Services::BeginTraceSection, &Platform::Services::EndTraceSection};

	i32 Measures(const char* name) {
		return EM_ASM_INT({ return performance.getEntriesByName(UTF8ToString($0), "measure").length; }, name);
	}

} // namespace

TEST(WebTraceTest, ZoneBecomesAMeasure) {
	EXPECT_EQ(Measures("WebTrace.Zone"), 0);
	ProfilerInternal::SetTraceBackend(&PageTrace);
	ProfilerInternal::RefreshTracing();
	{
		Profiler::ScopedZone zone(Profiler::RegisterSite("WebTrace.Zone"));
		Profiler::ScopedZone inner(Profiler::RegisterSite("WebTrace.Inner"));
	}
	ProfilerInternal::SetTraceBackend(nullptr);
	ProfilerInternal::RefreshTracing();
	EXPECT_EQ(Measures("WebTrace.Zone"), 1);
	EXPECT_EQ(Measures("WebTrace.Inner"), 1);
	EXPECT_FALSE(Platform::Services::IsSystemTracing());
}

#ifdef NDEBUG
TEST(WebTraceTest, WorkerErrorPrintsItsStack) {
	const i32 printed = EM_ASM_INT({
		const before = err;
		let seen = "";
		err = (text) => { seen += text; };
		self.dispatchEvent(new ErrorEvent("error", {error : new Error("WebTrace probe")}));
		err = before;
		return seen.includes("WebTrace probe") && (seen.includes(" at ") || seen.includes("@")) ? 1 : 0;
	});
	EXPECT_EQ(printed, 1);
}
#endif
