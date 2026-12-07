#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Types.h"
#include "Shalltear/Core/UI/Context.h"

#include "Shalltear/Editor/ChildProcess.h"
#include "Shalltear/Editor/EditorAPI.h"

#include "ToolArchives.h"
#include "Web/WebToolchain.h"

#include <memory>
#include <optional>

namespace Shalltear::WebToolsFlow {

	enum class State : u8 {
		Idle,
		AwaitingAnswer,
		Acquiring,
		Checking,
		Done,
		Declined,
		Failed,
		Cancelled
	};

	struct Options {
		WebToolchain::Versions versions;
		WebToolchain::DiscoveryOptions discovery;
		str curl;
		str tar;
		bool check = true;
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
		const str& GetCacheRoot() const { return _options.discovery.cacheRoot; }
		str DescribeFetch() const;
		str DescribeTools() const;
		str DescribeStep() const;
		std::optional<f32> GetFraction() const;
	private:
		void Fail(str message);
		void BeginCheck();

		Options _options;
		State _state = State::Idle;
		Vector<WebToolchain::Tool> _missing;
		std::unique_ptr<ToolArchives::Acquire> _acquire;
		ChildProcess _check;
		str _error;
	};

	SHALLTEAR_EDITOR_API void Begin(UI::Context& context);
	SHALLTEAR_EDITOR_API bool IsBusy();
	SHALLTEAR_EDITOR_API void Shutdown();

} // namespace Shalltear::WebToolsFlow
