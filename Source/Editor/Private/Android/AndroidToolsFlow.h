#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Types.h"
#include "Shalltear/Core/UI/Context.h"

#include "Shalltear/Editor/EditorAPI.h"

#include "Android/AndroidToolchain.h"

#include <memory>
#include <optional>
#include <string_view>

namespace Shalltear::AndroidToolsFlow {

	enum class State : u8 {
		Idle,
		ReadingLicense,
		AwaitingAnswer,
		Acquiring,
		Done,
		Declined,
		Failed,
		Cancelled
	};

	struct Options {
		AndroidToolchain::Versions versions;
		AndroidToolchain::DiscoveryOptions discovery;
		str manifestURL = str(AndroidToolchain::ManifestURL);
		str curl;
		str tar;
		// manifest download folder, never the cache (nothing written on decline)
		str workFolder;
	};

	SHALLTEAR_EDITOR_API bool GetDefaultOptions(Options& out, str& error);

	class SHALLTEAR_EDITOR_API Flow {
	public:
		explicit Flow(Options options);
		~Flow();

		Flow(const Flow&) = delete;
		Flow& operator=(const Flow&) = delete;

		void Start();
		void Pump();
		void Accept();
		void Decline();
		void Cancel();

		State GetState() const { return _state; }
		bool IsFinished() const;
		const str& GetLicenseText() const { return _license.GetText(); }
		const str& GetCacheRoot() const { return _options.discovery.cacheRoot; }
		str DescribeFetch() const;
		str DescribeStep() const;
		std::optional<f32> GetFraction() const;
		const AndroidToolchain::AcquireStatus* GetAcquireStatus() const;
	private:
		void Fail(str message);

		Options _options;
		State _state = State::Idle;
		Vector<AndroidToolchain::Component> _missing;
		AndroidToolchain::LicenseFetch _license;
		std::unique_ptr<AndroidToolchain::Acquire> _acquire;
		str _error;
	};

	// batch builds: fetch only with the license flag, never prompt
	SHALLTEAR_EDITOR_API bool AcquireMissing(str& error);

	SHALLTEAR_EDITOR_API void Begin(UI::Context& context);
	SHALLTEAR_EDITOR_API bool IsBusy();
	SHALLTEAR_EDITOR_API void Shutdown();

} // namespace Shalltear::AndroidToolsFlow
