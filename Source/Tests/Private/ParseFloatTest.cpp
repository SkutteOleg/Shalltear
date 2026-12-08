#include "TestsPCH.h"

#include "Shalltear/Core/ParseFloat.h"

#include <cmath>
#include <string_view>

using namespace Shalltear;

namespace {

	std::from_chars_result ParseF32(std::string_view text, f32& out) {
		return ParseFloat(text.data(), text.data() + text.size(), out);
	}

	std::from_chars_result ParseF64(std::string_view text, f64& out) {
		return ParseDouble(text.data(), text.data() + text.size(), out);
	}

} // anonymous namespace

TEST(ParseFloatTest, ParsesValidValuesAndExponents) {
	f32 f = 0.0f;
	auto r = ParseF32("3.25", f);
	EXPECT_EQ(r.ec, std::errc{});
	EXPECT_EQ(r.ptr, std::string_view("3.25").data() + 4);
	EXPECT_FLOAT_EQ(f, 3.25f);

	const std::string_view sci = "-1.5e-2";
	r = ParseF32(sci, f);
	EXPECT_EQ(r.ec, std::errc{});
	EXPECT_EQ(r.ptr, sci.data() + sci.size());
	EXPECT_FLOAT_EQ(f, -0.015f);

	const std::string_view leadingDot = ".5";
	r = ParseF32(leadingDot, f);
	EXPECT_EQ(r.ec, std::errc{});
	EXPECT_EQ(r.ptr, leadingDot.data() + leadingDot.size());
	EXPECT_FLOAT_EQ(f, 0.5f);

	const std::string_view trailingDot = "42.";
	r = ParseF32(trailingDot, f);
	EXPECT_EQ(r.ec, std::errc{});
	EXPECT_EQ(r.ptr, trailingDot.data() + trailingDot.size());
	EXPECT_FLOAT_EQ(f, 42.0f);

	const std::string_view negZero = "-0.0";
	r = ParseF32(negZero, f);
	EXPECT_EQ(r.ec, std::errc{});
	EXPECT_EQ(f, 0.0f);
	EXPECT_TRUE(std::signbit(f));

	f64 d = 0.0;
	const std::string_view dbl = "1234567890.125E+3";
	r = ParseF64(dbl, d);
	EXPECT_EQ(r.ec, std::errc{});
	EXPECT_EQ(r.ptr, dbl.data() + dbl.size());
	EXPECT_DOUBLE_EQ(d, 1234567890125.0);
}

TEST(ParseFloatTest, StopsAtTrailingCharactersAndHonorsEndBound) {
	const std::string_view raw = "12.5px";
	f32 f = 0.0f;
	auto r = ParseF32(raw, f);
	EXPECT_EQ(r.ec, std::errc{});
	EXPECT_EQ(r.ptr, raw.data() + 4);
	EXPECT_FLOAT_EQ(f, 12.5f);

	// sub-slice without null terminator must stop at end
	const std::string_view digits = "12345";
	r = ParseFloat(digits.data(), digits.data() + 2, f);
	EXPECT_EQ(r.ec, std::errc{});
	EXPECT_EQ(r.ptr, digits.data() + 2);
	EXPECT_FLOAT_EQ(f, 12.0f);

	// incomplete exponent leaves 'e' unconsumed
	const std::string_view brokenExp = "7e+x";
	r = ParseF32(brokenExp, f);
	EXPECT_EQ(r.ec, std::errc{});
	EXPECT_EQ(r.ptr, brokenExp.data() + 1);
	EXPECT_FLOAT_EQ(f, 7.0f);
}

TEST(ParseFloatTest, RejectsInvalidPrefixesWithoutMutatingOutput) {
	for (std::string_view bad : {"", " 1.0", "+1.0", "-", ".", "-.", "abc"}) {
		f32 f = 99.0f;
		auto rf = ParseF32(bad, f);
		EXPECT_EQ(rf.ec, std::errc::invalid_argument) << bad;
		EXPECT_EQ(rf.ptr, bad.data()) << bad;
		EXPECT_FLOAT_EQ(f, 99.0f) << bad;

		f64 d = 77.0;
		auto rd = ParseF64(bad, d);
		EXPECT_EQ(rd.ec, std::errc::invalid_argument) << bad;
		EXPECT_EQ(rd.ptr, bad.data()) << bad;
		EXPECT_DOUBLE_EQ(d, 77.0) << bad;
	}
}

TEST(ParseFloatTest, HandlesInfNanOverflowAndUnderflow) {
	f32 f = 0.0f;
	const std::string_view inf = "-INF";
	auto r = ParseF32(inf, f);
	EXPECT_EQ(r.ec, std::errc{});
	EXPECT_EQ(r.ptr, inf.data() + inf.size());
	EXPECT_TRUE(std::isinf(f) && std::signbit(f));

	const std::string_view nan = "NaN";
	r = ParseF32(nan, f);
	EXPECT_EQ(r.ec, std::errc{});
	EXPECT_EQ(r.ptr, nan.data() + nan.size());
	EXPECT_TRUE(std::isnan(f));

	f = 5.0f;
	const std::string_view overflow = "1e500";
	r = ParseF32(overflow, f);
	EXPECT_EQ(r.ec, std::errc::result_out_of_range);
	EXPECT_EQ(r.ptr, overflow.data() + overflow.size());
	EXPECT_FLOAT_EQ(f, 5.0f);

	f = 5.0f;
	const std::string_view underflow = "1e-500";
	r = ParseF32(underflow, f);
	EXPECT_EQ(r.ec, std::errc::result_out_of_range);
	EXPECT_EQ(r.ptr, underflow.data() + underflow.size());
	EXPECT_FLOAT_EQ(f, 5.0f);

	f64 d = 3.0;
	const std::string_view dblOverflow = "1e500";
	r = ParseF64(dblOverflow, d);
	EXPECT_EQ(r.ec, std::errc::result_out_of_range);
	EXPECT_DOUBLE_EQ(d, 3.0);
}
