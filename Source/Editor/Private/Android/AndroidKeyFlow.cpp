#include "Android/AndroidKeyFlow.h"

#include "Shalltear/Core/Frame/FrameStages.h"
#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Memory.h"

#include "Shalltear/Editor/BuildProfile.h"
#include "Shalltear/Editor/BuildTarget.h"
#include "Shalltear/Editor/ChildProcess.h"

#include "SceneFileFlows.h"
#include "Android/AndroidSigning.h"
#include "Targets/AndroidTarget.h"

#include <algorithm>
#include <charconv>
#include <filesystem>
#include <format>
#include <memory>

namespace Shalltear::AndroidKeyFlow {

	namespace {

		namespace fs = std::filesystem;

		struct Creation {
			ChildProcess child;
			str projectPath;
			str profile;
			AndroidKeystore::CreateDesc desc;
		};

		std::unique_ptr<Creation> _creation;
		str _lastError;
		bool _stageRegistered = false;
		const char OWNER = 0;

		void Wipe(str& text) {
			std::fill(text.begin(), text.end(), '\0');
			text.clear();
		}

		bool Resolve(const BuildIssueActions::Request& request, ResolvedProfile& out) {
			Vector<BuildSettingDesc> schema{GetMemoryResource(MemTag::Editor)};
			BuildTargetRegistry::GetSchemaFor(AndroidTarget::Id, schema);
			BuildProfileOps::ResolveProfile(request.projectPath, request.profile, schema, out);
			return !out.name.empty() || !out.settings.empty();
		}

		str Setting(const ResolvedProfile& profile, std::string_view key) {
			const ResolvedSetting* setting = profile.Find(key);
			return setting ? setting->value : str();
		}

		str ProfileRelative(const str& projectPath, const str& path) {
			std::error_code ec;
			const fs::path relative = fs::path{path}.lexically_relative(fs::path{projectPath});
			const str text = relative.generic_string();
			return text.empty() || text.starts_with("..") ? fs::path{path}.generic_string() : text;
		}

		void PumpStage(const FrameStageArgs&, void*) {
			Pump();
		}

		void Finish(i32 exitCode) {
			Creation& creation = *_creation;
			Vector<str> lines{GetMemoryResource(MemTag::Editor)};
			creation.child.DrainLines(lines);
			std::error_code ec;
			const str& keystore = creation.desc.keystore;
			if (exitCode != 0 || !fs::is_regular_file(fs::path{keystore}, ec)) {
				str output;
				for (const str& line : lines) {
					output += (output.empty() ? "" : " ") + line;
				}
				_lastError = std::format("keytool couldn't create '{}' (exit code {}): {}", keystore, exitCode, output);
				SLT_LOG_ERROR("Build", "{}", _lastError);
			} else {
				const str profilePath = BuildProfileOps::GetProfilePath(creation.projectPath, creation.profile);
				BuildProfile stored;
				BuildProfileOps::LoadProfile(profilePath, stored);
				stored.SetString("keystore", ProfileRelative(creation.projectPath, keystore));
				stored.SetString("keyAlias", creation.desc.alias);
				if (!BuildProfileOps::SaveProfile(profilePath, stored)) {
					_lastError = std::format("'{}' was created but profile '{}' couldn't be saved. Set keystore + keyAlias manually.", keystore, creation.profile);
					SLT_LOG_ERROR("Build", "{}", _lastError);
				} else {
					_lastError.clear();
					AndroidSigning::RememberPasswords(keystore, creation.desc.alias, creation.desc.password, {});
					SLT_LOG_INFO("Build",
								 "keystore '{}' created with key '{}' (valid {} years) and set on profile '{}'. Back it up + keep it private (Google Play "
								 "takes updates signed with this key only).",
								 keystore, creation.desc.alias, creation.desc.validityYears, creation.profile);
				}
			}
			Wipe(creation.desc.password);
			_creation.reset();
			BuildIssueActions::NotifyFinished();
		}

	} // anonymous namespace

	void AskPassword(const BuildIssueActions::Request& request) {
		ResolvedProfile profile;
		if (!request.context || !Resolve(request, profile)) {
			return;
		}
		const str keystore = AndroidSigning::GetKeystorePath(request.projectPath, profile);
		const str alias = Setting(profile, "keyAlias");
		if (keystore.empty()) {
			return;
		}
		const SceneFileFlows::FormField fields[] = {
			{"Keystore password", {}, TextInputKind::Password},
			{"Key password (only for an older store with 2 passwords)", {}, TextInputKind::Password},
		};
		SceneFileFlows::OpenFormPopup(*request.context, std::format("Password of {}", fs::path{keystore}.filename().generic_string()), fields, "OK",
									  [keystore, alias](std::span<const str> values) -> str {
										  if (values.empty() || values[0].empty()) {
											  return "Enter the keystore's password.";
										  }
										  AndroidSigning::RememberPasswords(keystore, alias, values[0], values.size() > 1 ? values[1] : str());
										  SLT_LOG_INFO("Build", "the password of '{}' is held in memory until the editor closes", keystore);
										  BuildIssueActions::NotifyFinished();
										  return {};
									  });
	}

	void AskNewKeystore(const BuildIssueActions::Request& request) {
		if (!request.context) {
			return;
		}
		const str file = (fs::path{request.projectPath} / "Android" / "upload.keystore").generic_string();
		const SceneFileFlows::FormField fields[] = {
			{"File", file, TextInputKind::Text},
			{"Password (6 or more characters)", {}, TextInputKind::Password},
			{"Password again", {}, TextInputKind::Password},
			{"Key alias", "upload", TextInputKind::Text},
			{"Validity in years", std::format("{}", AndroidKeystore::DEFAULT_VALIDITY_YEARS), TextInputKind::Number},
			{"Owner's name", {}, TextInputKind::Text},
			{"Organization", {}, TextInputKind::Text},
		};
		SceneFileFlows::OpenFormPopup(*request.context, "Create Keystore", fields, "Create",
									  [project = request.projectPath, profile = request.profile](std::span<const str> values) -> str {
										  if (values.size() < 7) {
											  return "The form lost a field.";
										  }
										  AndroidKeystore::CreateDesc desc;
										  desc.keystore = fs::path{values[0]}.is_absolute() ? values[0] : (fs::path{project} / values[0]).generic_string();
										  desc.password = values[1];
										  desc.alias = values[3];
										  const str& years = values[4];
										  const auto parsed = std::from_chars(years.data(), years.data() + years.size(), desc.validityYears);
										  if (parsed.ec != std::errc{} || parsed.ptr != years.data() + years.size()) {
											  return "Validity is a whole number of years.";
										  }
										  desc.ownerName = values[5];
										  desc.organization = values[6];
										  if (const str problem = AndroidKeystore::CheckCreateDesc(desc, values[2]); !problem.empty()) {
											  return problem;
										  }
										  str error;
										  return StartCreate(project, profile, std::move(desc), error) ? str() : error;
									  });
	}

	bool StartCreate(const str& projectPath, const str& profile, AndroidKeystore::CreateDesc desc, str& error) {
		if (_creation) {
			error = "a keystore is being created. Wait for it to finish.";
			return false;
		}
		const AndroidTools tools = AndroidTools::Locate();
		std::error_code ec;
		if (!fs::is_regular_file(fs::path{tools.keytool}, ec)) {
			error = "Android tools are missing: the JDK's keytool. Fetch the Android tools.";
			return false;
		}
		fs::create_directories(fs::path{desc.keystore}.parent_path(), ec);
		auto creation = std::make_unique<Creation>();
		creation->projectPath = projectPath;
		creation->profile = profile;
		const AndroidSigning::Command command = AndroidKeystore::MakeCreateCommand(tools, desc);
		creation->desc = std::move(desc);
		if (!creation->child.Start(command.commandLine, projectPath, command.variables)) {
			error = "keytool couldn't be started";
			Wipe(creation->desc.password);
			return false;
		}
		SLT_LOG_INFO("Build", "creating keystore '{}'", creation->desc.keystore);
		_creation = std::move(creation);
		if (!_stageRegistered) {
			_stageRegistered = FrameStages::Register(FrameStage::EndFrame, FrameStagePosition::Normal, &PumpStage, nullptr, &OWNER);
		}
		return true;
	}

	void Pump() {
		if (!_creation) {
			return;
		}
		i32 exitCode = 0;
		if (_creation->child.TryFinish(exitCode)) {
			Finish(exitCode);
		}
	}

	bool IsBusy() {
		return _creation != nullptr;
	}

	const str& GetLastError() {
		return _lastError;
	}

	void Shutdown() {
		if (_creation) {
			_creation->child.Kill();
			Wipe(_creation->desc.password);
			_creation.reset();
		}
		if (_stageRegistered) {
			FrameStages::UnregisterOwnedBy(&OWNER);
			_stageRegistered = false;
		}
		_lastError.clear();
		AndroidSigning::ForgetAllPasswords();
	}

} // namespace Shalltear::AndroidKeyFlow
