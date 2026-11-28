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

		struct Remembered {
			str keystore;
			str alias;
			str storePassword;
			str keyPassword;
		};

		Vector<Remembered>& GetRemembered() {
			static Vector<Remembered> remembered{GetMemoryResource(MemTag::Editor)};
			return remembered;
		}

		str Normalized(const str& path) {
			std::error_code ec;
			fs::path absolute = fs::absolute(fs::path{path}, ec);
			return (ec ? fs::path{path} : absolute).lexically_normal().generic_string();
		}

		const Remembered* FindRemembered(const str& keystore, const str& alias) {
			const str normalized = Normalized(keystore);
			for (const Remembered& entry : GetRemembered()) {
				if (entry.keystore == normalized && entry.alias == alias) {
					return &entry;
				}
			}
			return nullptr;
		}

		void Wipe(str& text) {
			std::fill(text.begin(), text.end(), '\0');
			text.clear();
		}

	} // anonymous namespace

	str GetKeystorePath(const str& projectPath, const ResolvedProfile& profile) {
		const str keystore = Setting(profile, "keystore");
		if (keystore.empty()) {
			return {};
		}
		return fs::path(keystore).is_absolute() ? keystore : (fs::path(projectPath) / keystore).generic_string();
	}

	PasswordSource GetPasswordSource(const str& projectPath, const ResolvedProfile& profile) {
		const str keystore = GetKeystorePath(projectPath, profile);
		if (keystore.empty()) {
			return PasswordSource::DebugKey;
		}
		if (!RawSetting(profile, "keystorePassword").empty()) {
			return PasswordSource::Environment;
		}
		return FindRemembered(keystore, Setting(profile, "keyAlias")) ? PasswordSource::Remembered : PasswordSource::Missing;
	}

	void RememberPasswords(const str& keystore, const str& alias, str storePassword, str keyPassword) {
		ForgetPasswords(keystore);
		GetRemembered().push_back(Remembered{Normalized(keystore), alias, std::move(storePassword), std::move(keyPassword)});
	}

	bool ForgetPasswords(const str& keystore) {
		const str normalized = Normalized(keystore);
		Vector<Remembered>& remembered = GetRemembered();
		const size_t before = remembered.size();
		for (Remembered& entry : remembered) {
			if (entry.keystore == normalized) {
				Wipe(entry.storePassword);
				Wipe(entry.keyPassword);
			}
		}
		std::erase_if(remembered, [&normalized](const Remembered& entry) { return entry.keystore == normalized; });
		return remembered.size() != before;
	}

	void ForgetAllPasswords() {
		for (Remembered& entry : GetRemembered()) {
			Wipe(entry.storePassword);
			Wipe(entry.keyPassword);
		}
		GetRemembered().clear();
	}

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
		out.keystore = GetKeystorePath(projectPath, profile);
		out.alias = Setting(profile, "keyAlias");
		if (out.alias.empty()) {
			error = std::format("keystore '{}' needs keyAlias.", keystore);
			return false;
		}
		if (RawSetting(profile, "keystorePassword").empty()) {
			if (const Remembered* remembered = FindRemembered(out.keystore, out.alias)) {
				out.storePassword = remembered->storePassword;
				out.keyPassword = remembered->keyPassword.empty() ? remembered->storePassword : remembered->keyPassword;
				return true;
			}
			error = std::format("keystore '{}' needs its password. Enter it in the Build Profiles panel (or set keystorePassword to ${{ENV:NAME}}).", keystore);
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

	Command MakeBundleSignCommand(const AndroidTools& tools, const Key& key, const str& input, const str& output) {
		Command command;
		const str storeName = MakeVariableName();
		const str keyName = MakeVariableName();
		command.commandLine = std::format("{} -keystore {} -storepass:env {} -keypass:env {} -signedjar {} {} {}", QuoteCommandArgument(tools.jarsigner),
										  QuoteCommandArgument(key.keystore), storeName, keyName, QuoteCommandArgument(output), QuoteCommandArgument(input),
										  QuoteCommandArgument(key.alias));
		command.variables.push_back(ChildVariable{storeName, key.storePassword});
		command.variables.push_back(ChildVariable{keyName, key.keyPassword});
		return command;
	}

} // namespace Shalltear::AndroidSigning
