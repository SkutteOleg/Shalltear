#pragma once

#include "Shalltear/Core/Containers.h"
#include "Shalltear/Core/Types.h"

#include "Shalltear/Editor/ChildProcess.h"
#include "Shalltear/Editor/EditorAPI.h"

#include "Targets/AndroidTarget.h"

#include <string_view>

namespace Shalltear::AndroidDebug {

	struct Options {
		str serial;
		str package;
		str abi;
		str projectPath;
	};

	SHALLTEAR_EDITOR_API str FindServer(const AndroidTools& tools, std::string_view abi);

	SHALLTEAR_EDITOR_API str GetSocketName(std::string_view package);

	SHALLTEAR_EDITOR_API void MakeSetupSteps(const str& server, const Options& options, Vector<str>& out);

	SHALLTEAR_EDITOR_API str MakeServerCommand(const AndroidTools& tools, const Options& options);

	SHALLTEAR_EDITOR_API void MakeAttachCommands(const Options& options, u32 pid, Vector<str>& out);

	SHALLTEAR_EDITOR_API str RenderAttachConfiguration(const Options& options, u32 pid);

	class SHALLTEAR_EDITOR_API Session {
	public:
		~Session();
		bool Start(const AndroidTools& tools, Options options, str& error);
		void Stop();
		bool IsRunning() const { return _server.IsRunning(); }
		u32 GetPid() const { return _pid; }
	private:
		Options _options;
		AndroidTools _tools;
		ChildProcess _server;
		u32 _pid = 0;
	};

} // namespace Shalltear::AndroidDebug
