#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/Editor/ChildProcess.h"
#include "Shalltear/Editor/EditorAPI.h"

#include "Targets/AndroidTarget.h"

#include <atomic>
#include <functional>
#include <string_view>
#include <thread>

namespace Shalltear::AndroidToolchain {

	inline constexpr std::string_view LicenseURL = "https://developer.android.com/studio/terms";
	inline constexpr std::string_view ManifestURL = "https://dl.google.com/android/repository/repository2-3.xml";
	inline constexpr std::string_view FetchToolsAction = "android-fetch-tools";

	struct Archive {
		str url;
		u64 size = 0;
		str sha256;
	};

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

	// zip entry name -> path under target (empty to skip)
	using WantedFn = std::function<str(std::string_view name)>;

	SHALLTEAR_EDITOR_API WantedFn GetWanted(const Versions& versions, Component component);

	SHALLTEAR_EDITOR_API bool ExtractZip(const str& archive, const str& target, const WantedFn& wanted, const std::atomic<bool>* cancel, u32& extracted,
										 str& error);

	enum class Step : u8 {
		Idle,
		Downloading,
		Verifying,
		Extracting,
		Done,
		Failed,
		Cancelled
	};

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

		const AcquireStatus& GetStatus() const { return _status; }
		bool IsFinished() const;
		str DescribeStep() const;
	private:
		void BeginComponent();
		void BeginDownload();
		void BeginVerify();
		void BeginExtract();
		void FinishComponent();
		bool Retry();
		bool RetryExtract();
		void Fail(str message);
		void Join();
		const Archive& CurrentArchive() const;
		str FinalFolder() const;

		AcquireOptions _options;
		AcquireStatus _status;
		ChildProcess _child;
		std::thread _worker;
		std::atomic<bool> _workerDone{false};
		std::atomic<bool> _cancel{false};
		bool _workerOk = false;
		str _workerResult;
		str _work;
		str _archive;
		str _staged;
		bool _retried = false;
		bool _extractRetried = false;
	};

} // namespace Shalltear::AndroidToolchain
