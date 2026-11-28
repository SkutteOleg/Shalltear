#include "Android/AndroidSigning.h"

#include "Shalltear/Core/FileSystem.h"

#include <filesystem>
#include <format>
#include <random>
#include <system_error>

namespace Shalltear::AndroidSigning {

	namespace {

		namespace fs = std::filesystem;

		str Setting(const ResolvedProfile& profile, std::string_view key) {
			const ResolvedSetting* setting = profile.Find(key);
			return setting ? setting->value : str();
		}

		str RawSetting(const ResolvedProfile& profile, std::string_view key) {
			const ResolvedSetting* setting = profile.Find(key);
			return setting ? setting->rawValue : str();
		}

		bool ReadPassword(const ResolvedProfile& profile, std::string_view key, str& out, str& error) {
			const str raw = RawSetting(profile, key);
			out = Setting(profile, key);
			if (!AndroidTarget::IsEnvironmentReference(raw)) {
				error = std::format("'{}' must be ${{ENV:NAME}} (or empty to be asked at build).", key);
				return false;
			}
			if (out.empty() || out == raw) {
				error = std::format("'{}' uses {} (not set on this machine).", key, raw);
				return false;
			}
			return true;
		}

	} // anonymous namespace

	str GetDebugKeystorePath() {
		const Path userData = FileSystem::GetUserDataDirectory();
		if (userData.ToString().empty()) {
			return {};
		}
		return (userData / "Shalltear" / "Android" / "debug.keystore").ToString();
	}

	Key MakeDebugKey(const str& keystore) {
		Key key;
		key.keystore = keystore;
		key.alias = str(DebugAlias);
		key.storePassword = str(DebugPassword);
		key.keyPassword = str(DebugPassword);
		key.debug = true;
		return key;
	}

	bool ResolveKey(const str& projectPath, const ResolvedProfile& profile, Key& out, str& error) {
		const str keystore = Setting(profile, "keystore");
		if (keystore.empty()) {
			out = MakeDebugKey(GetDebugKeystorePath());
			if (out.keystore.empty()) {
				error = "this machine has no user data folder for the debug key";
				return false;
			}
			return true;
		}
		out = Key{};
		out.keystore = fs::path(keystore).is_absolute() ? keystore : (fs::path(projectPath) / keystore).generic_string();
		out.alias = Setting(profile, "keyAlias");
		if (out.alias.empty()) {
			error = std::format("keystore '{}' needs keyAlias.", keystore);
			return false;
		}
		if (RawSetting(profile, "keystorePassword").empty()) {
			error = std::format("keystore '{}' needs keystorePassword (${{ENV:NAME}}).", keystore);
			return false;
		}
		if (!ReadPassword(profile, "keystorePassword", out.storePassword, error)) {
			return false;
		}
		if (RawSetting(profile, "keyPassword").empty()) {
			out.keyPassword = out.storePassword;
			return true;
		}
		return ReadPassword(profile, "keyPassword", out.keyPassword, error);
	}

	str MakeVariableName() {
		static std::random_device device;
		std::uniform_int_distribution<u32> digits(0, 0xFFFFFFFFu);
		return std::format("SLT_SIGN_{:08X}{:08X}", digits(device), digits(device));
	}

	Command MakeDebugKeystoreCommand(const AndroidTools& tools, const Key& key) {
		Command command;
		std::error_code ec;
		if (fs::exists(fs::path{key.keystore}, ec)) {
			return command;
		}
		const str password = MakeVariableName();
		command.commandLine = std::format("{} -genkeypair -noprompt -keystore {} -storetype PKCS12 -alias {} -keyalg RSA -keysize 2048 -validity 10000 "
										  "-dname {} -storepass:env {} -keypass:env {}",
										  QuoteCommandArgument(tools.keytool), QuoteCommandArgument(key.keystore), QuoteCommandArgument(key.alias),
										  QuoteCommandArgument("CN=Android Debug,O=Android,C=US"), password, password);
		command.variables.push_back(ChildVariable{password, key.storePassword});
		return command;
	}

	Command MakeSignCommand(const AndroidTools& tools, const Key& key, const str& input, const str& output) {
		Command command;
		const str storeName = MakeVariableName();
		const str keyName = MakeVariableName();
		command.commandLine = std::format("{} -jar {} sign --v1-signing-enabled false --ks {} --ks-key-alias {} --ks-pass env:{} --key-pass env:{} --out {} {}",
										  QuoteCommandArgument(tools.java), QuoteCommandArgument(tools.apksigner), QuoteCommandArgument(key.keystore),
										  QuoteCommandArgument(key.alias), storeName, keyName, QuoteCommandArgument(output), QuoteCommandArgument(input));
		command.variables.push_back(ChildVariable{storeName, key.storePassword});
		command.variables.push_back(ChildVariable{keyName, key.keyPassword});
		return command;
	}

} // namespace Shalltear::AndroidSigning
