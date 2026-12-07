#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/Editor/ChildProcess.h"
#include "Shalltear/Editor/EditorAPI.h"

#include "Targets/AndroidTarget.h"
#include "ToolArchives.h"

#include <string_view>

namespace Shalltear::AndroidToolchain {

	inline constexpr std::string_view LicenseURL = "https://developer.android.com/studio/terms";
	inline constexpr std::string_view ManifestURL = "https://dl.google.com/android/repository/repository2-3.xml";
	inline constexpr std::string_view FetchToolsAction = "android-fetch-tools";

	using Archive = ToolArchives::Archive;

	struct Versions {
		i32 minAPI = 0;
		i32 targetAPI = 0;
		Vector<str> abis;
		str licenseId;
		str licenseHash;
		str licenseTextSHA256;
		str ndkVersion;
		Archive ndk;
		str buildToolsVersion;
		Archive buildTools;
		str platformToolsVersion;
		Archive platformTools;
		i32 platformAPI = 0;
		i32 platformRevision = 0;
		Archive platform;
		str jdkVersion;
		i32 jdkLine = 0;
		Archive jdk;
		str bundletoolVersion;
		Archive bundletool;
		str validationLayerVersion;
		Archive validationLayer;
		str gradleVersion;
		Archive gradle;
		str gradlePluginVersion;
		u32 apkMegabytes = 0;
		u32 baseModuleMegabytes = 0;
		u32 assetPackMegabytes = 0;
	};

	SHALLTEAR_EDITOR_API bool ParseVersions(std::string_view json, std::string_view host, Versions& out, str& error);

	SHALLTEAR_EDITOR_API std::string_view GetHostName();

	enum class Component : u8 {
		JDK,
		NDK,
		BuildTools,
		Platform,
		PlatformTools,
		Bundletool,
		ValidationLayer,
		// fetched by the 1st Gradle build, never by the tools dialog
		Gradle,
		Count
	};

	SHALLTEAR_EDITOR_API std::string_view GetComponentName(Component component);

	SHALLTEAR_EDITOR_API const Archive& GetArchive(const Versions& versions, Component component);

	SHALLTEAR_EDITOR_API str GetRequiredVersion(const Versions& versions, Component component);

	enum class Status : u8 {
		Missing,
		WrongVersion,
		Found
	};

	struct Found {
		Component component = Component::JDK;
		Status status = Status::Missing;
		str folder;
		str version;
		str required;
		str source;
	};

	struct DiscoveryOptions {
		str sdkOverride;
		str ndkOverride;
		str jdkOverride;
		str cacheRoot;
		str checkoutRoot;
		str androidHome;
		str javaHome;
	};

	SHALLTEAR_EDITOR_API DiscoveryOptions GetDefaultDiscovery();

	SHALLTEAR_EDITOR_API str GetCacheRoot();

	SHALLTEAR_EDITOR_API bool LoadVersions(Versions& out, DiscoveryOptions& discovery, str& error);

	struct SHALLTEAR_EDITOR_API Discovery {
		Vector<Found> components;

		bool IsComplete() const;
		const Found& Get(Component component) const;
	};

	SHALLTEAR_EDITOR_API Discovery Discover(const Versions& versions, const DiscoveryOptions& options);

	SHALLTEAR_EDITOR_API str Describe(const Discovery& discovery);

	SHALLTEAR_EDITOR_API str DescribeMissing(const Discovery& discovery);

	SHALLTEAR_EDITOR_API void FillTools(const Versions& versions, const Discovery& discovery, AndroidTools& tools);

	SHALLTEAR_EDITOR_API bool ExtractLicenseText(std::string_view manifest, std::string_view id, str& out);

	SHALLTEAR_EDITOR_API str NormalizeLicenseText(std::string_view text);

	SHALLTEAR_EDITOR_API str GetAcceptanceHash(std::string_view text);

	SHALLTEAR_EDITOR_API bool WriteAcceptance(const str& root, std::string_view id, std::string_view hash, str& error);

	SHALLTEAR_EDITOR_API str DescribeLicenseChange(const Versions& versions, std::string_view text);

	class SHALLTEAR_EDITOR_API LicenseFetch {
	public:
		void Start(const str& folder, std::string_view id, const str& curl = {}, const str& url = str(ManifestURL));
		void Pump();
		void Cancel();
		bool IsFinished() const { return _finished; }
		const str& GetText() const { return _text; }
		const str& GetError() const { return _error; }
	private:
		ChildProcess _child;
		str _manifest;
		str _id;
		str _text;
		str _error;
		bool _started = false;
		bool _finished = false;
	};

	SHALLTEAR_EDITOR_API void SetBatchMode(bool batch, bool acceptLicense);
	SHALLTEAR_EDITOR_API bool IsBatchMode();
	SHALLTEAR_EDITOR_API bool IsLicenseAccepted();

	SHALLTEAR_EDITOR_API Vector<Component> GetMissingComponents(const Discovery& discovery);

	using ToolArchives::WantedFn;

	SHALLTEAR_EDITOR_API WantedFn GetWanted(const Versions& versions, Component component);

	using ToolArchives::ExtractZip;

	using ToolArchives::Step;

	struct AcquireOptions {
		Versions versions;
		str cacheRoot;
		str curl;
		str tar;
		Vector<Component> components;
		str licenseHash;
	};

	struct AcquireStatus {
		Step step = Step::Idle;
		Component component = Component::JDK;
		u32 index = 0;
		u32 count = 0;
		u64 bytesDone = 0;
		u64 bytesTotal = 0;
		u32 retries = 0;
		str error;
	};

	class SHALLTEAR_EDITOR_API Acquire {
	public:
		explicit Acquire(AcquireOptions options);
		~Acquire();

		Acquire(const Acquire&) = delete;
		Acquire& operator=(const Acquire&) = delete;

		void Start();
		void Pump();
		void Cancel();
		bool Run();

		const AcquireStatus& GetStatus() const;
		bool IsFinished() const { return _acquire.IsFinished(); }
		str DescribeStep() const { return _acquire.DescribeStep(); }
	private:
		AcquireOptions _options;
		ToolArchives::Acquire _acquire;
		mutable AcquireStatus _status;
	};

} // namespace Shalltear::AndroidToolchain
