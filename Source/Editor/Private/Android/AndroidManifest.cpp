#include "Android/AndroidManifest.h"

#include <algorithm>
#include <format>

namespace Shalltear::AndroidManifest {

	namespace {

		constexpr u32 MAX_DEPTH = 32;
		constexpr std::string_view AndroidName = "android:name";
		constexpr std::string_view CorePermissions[] = {"android.permission.VIBRATE"};

		bool IsSpace(char c) {
			return c == ' ' || c == '\t' || c == '\n' || c == '\r';
		}

		bool IsNameStart(char c) {
			return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
		}

		bool IsNameChar(char c) {
			return IsNameStart(c) || (c >= '0' && c <= '9') || c == '-' || c == '.' || c == ':';
		}

		class Parser {
		public:
			Parser(std::string_view text, str& error)
				: _text(text), _error(error) {}

			bool Parse(Element& root) {
				if (_text.starts_with("\xEF\xBB\xBF")) {
					_pos = 3;
				}
				if (Starts("<?xml")) {
					const size_t end = _text.find("?>", _pos);
					if (end == std::string_view::npos) {
						return Fail("unterminated XML declaration");
					}
					Advance(end + 2 - _pos);
				}
				if (!SkipMisc()) {
					return false;
				}
				if (_pos >= _text.size() || _text[_pos] != '<') {
					return Fail("no root element");
				}
				if (!ParseElement(root, 0)) {
					return false;
				}
				if (!SkipMisc()) {
					return false;
				}
				if (_pos < _text.size()) {
					return Fail("content after the root element");
				}
				return true;
			}
		private:
			std::string_view _text;
			str& _error;
			size_t _pos = 0;
			u32 _line = 1;

			bool Fail(std::string_view what) {
				_error = std::format("line {}: {}", _line, what);
				return false;
			}

			bool Starts(std::string_view literal) const {
				return _text.substr(_pos, literal.size()) == literal;
			}

			void Advance(size_t count) {
				for (size_t index = 0; index < count && _pos < _text.size(); ++index) {
					if (_text[_pos] == '\n') {
						++_line;
					}
					++_pos;
				}
			}

			void SkipSpace() {
				while (_pos < _text.size() && IsSpace(_text[_pos])) {
					Advance(1);
				}
			}

			bool SkipMisc() {
				while (true) {
					SkipSpace();
					if (Starts("<!--")) {
						const size_t end = _text.find("-->", _pos + 4);
						if (end == std::string_view::npos) {
							return Fail("unterminated comment");
						}
						Advance(end + 3 - _pos);
						continue;
					}
					if (Starts("<!") || Starts("<?")) {
						return Fail(std::format("'{}' isn't supported in a manifest file", _text.substr(_pos, std::min<size_t>(9, _text.size() - _pos))));
					}
					return true;
				}
			}

			bool ParseName(str& out) {
				if (_pos >= _text.size() || !IsNameStart(_text[_pos])) {
					return Fail("expected a name");
				}
				const size_t start = _pos;
				while (_pos < _text.size() && IsNameChar(_text[_pos])) {
					++_pos;
				}
				out.assign(_text.substr(start, _pos - start));
				return true;
			}

			bool AppendReference(std::string_view body, str& out) {
				if (body == "lt") {
					out += '<';
				} else if (body == "gt") {
					out += '>';
				} else if (body == "amp") {
					out += '&';
				} else if (body == "quot") {
					out += '"';
				} else if (body == "apos") {
					out += '\'';
				} else if (body.size() >= 2 && body[0] == '#') {
					const bool hex = body[1] == 'x' || body[1] == 'X';
					const std::string_view digits = body.substr(hex ? 2 : 1);
					if (digits.empty() || digits.size() > 6) {
						return Fail(std::format("bad character reference '&{};'", body));
					}
					u32 code = 0;
					for (char c : digits) {
						u32 value = 0;
						if (c >= '0' && c <= '9') {
							value = static_cast<u32>(c - '0');
						} else if (hex && c >= 'a' && c <= 'f') {
							value = static_cast<u32>(c - 'a') + 10;
						} else if (hex && c >= 'A' && c <= 'F') {
							value = static_cast<u32>(c - 'A') + 10;
						} else {
							return Fail(std::format("bad character reference '&{};'", body));
						}
						code = code * (hex ? 16u : 10u) + value;
					}
					if (code == 0 || code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF)) {
						return Fail(std::format("bad character reference '&{};'", body));
					}
					if (code < 0x80) {
						out += static_cast<char>(code);
					} else if (code < 0x800) {
						out += static_cast<char>(0xC0 | (code >> 6));
						out += static_cast<char>(0x80 | (code & 0x3F));
					} else if (code < 0x10000) {
						out += static_cast<char>(0xE0 | (code >> 12));
						out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
						out += static_cast<char>(0x80 | (code & 0x3F));
					} else {
						out += static_cast<char>(0xF0 | (code >> 18));
						out += static_cast<char>(0x80 | ((code >> 12) & 0x3F));
						out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
						out += static_cast<char>(0x80 | (code & 0x3F));
					}
				} else {
					return Fail(std::format("unknown entity '&{};'", body));
				}
				return true;
			}

			bool ParseValue(str& out) {
				if (_pos >= _text.size() || (_text[_pos] != '"' && _text[_pos] != '\'')) {
					return Fail("expected a quoted attribute value");
				}
				const char quote = _text[_pos];
				Advance(1);
				out.clear();
				while (_pos < _text.size() && _text[_pos] != quote) {
					const char c = _text[_pos];
					if (c == '<') {
						return Fail("'<' inside an attribute value");
					}
					if (c == '&') {
						const size_t end = _text.find(';', _pos);
						if (end == std::string_view::npos || end - _pos > 10) {
							return Fail("unterminated entity reference");
						}
						if (!AppendReference(_text.substr(_pos + 1, end - _pos - 1), out)) {
							return false;
						}
						Advance(end + 1 - _pos);
						continue;
					}
					out += IsSpace(c) ? ' ' : c;
					Advance(1);
				}
				if (_pos >= _text.size()) {
					return Fail("unterminated attribute value");
				}
				Advance(1);
				return true;
			}

			bool ParseElement(Element& out, u32 depth) {
				if (depth >= MAX_DEPTH) {
					return Fail("elements nested too deep");
				}
				Advance(1);
				if (!ParseName(out.tag)) {
					return false;
				}
				while (true) {
					const size_t before = _pos;
					SkipSpace();
					if (_pos >= _text.size()) {
						return Fail(std::format("unterminated <{}>", out.tag));
					}
					if (Starts("/>")) {
						Advance(2);
						return true;
					}
					if (_text[_pos] == '>') {
						Advance(1);
						break;
					}
					if (_pos == before) {
						return Fail(std::format("expected a space before an attribute of <{}>", out.tag));
					}
					str name;
					str value;
					if (!ParseName(name)) {
						return false;
					}
					SkipSpace();
					if (_pos >= _text.size() || _text[_pos] != '=') {
						return Fail(std::format("expected '=' after '{}'", name));
					}
					Advance(1);
					SkipSpace();
					if (!ParseValue(value)) {
						return false;
					}
					if (out.Find(name)) {
						return Fail(std::format("'{}' appears twice on <{}>", name, out.tag));
					}
					out.attributes.emplace_back(std::move(name), std::move(value));
				}
				while (true) {
					if (!SkipMisc()) {
						return false;
					}
					if (_pos >= _text.size()) {
						return Fail(std::format("<{}> is never closed", out.tag));
					}
					if (Starts("</")) {
						Advance(2);
						str closing;
						if (!ParseName(closing)) {
							return false;
						}
						SkipSpace();
						if (_pos >= _text.size() || _text[_pos] != '>' || closing != out.tag) {
							return Fail(std::format("</{}> doesn't close <{}>", closing, out.tag));
						}
						Advance(1);
						return true;
					}
					if (_text[_pos] != '<') {
						return Fail(std::format("text inside <{}> isn't supported in a manifest file", out.tag));
					}
					Element child;
					if (!ParseElement(child, depth + 1)) {
						return false;
					}
					out.children.push_back(std::move(child));
				}
			}
		};

		void AppendEscaped(str& out, std::string_view value) {
			for (char c : value) {
				switch (c) {
				case '&':
					out += "&amp;";
					break;
				case '<':
					out += "&lt;";
					break;
				case '>':
					out += "&gt;";
					break;
				case '"':
					out += "&quot;";
					break;
				default:
					out += c;
					break;
				}
			}
		}

		void WriteElement(str& out, const Element& element, u32 indent) {
			out.append(indent, '\t');
			out += '<';
			out += element.tag;
			for (const auto& [name, value] : element.attributes) {
				out += ' ';
				out += name;
				out += "=\"";
				AppendEscaped(out, value);
				out += '"';
			}
			if (element.children.empty()) {
				out += " />\n";
				return;
			}
			out += ">\n";
			for (const Element& child : element.children) {
				WriteElement(out, child, indent + 1);
			}
			out.append(indent, '\t');
			out += "</";
			out += element.tag;
			out += ">\n";
		}

		void AddUnique(Vector<str>& out, std::string_view value) {
			if (!value.empty() && std::find(out.begin(), out.end(), value) == out.end()) {
				out.emplace_back(value);
			}
		}

		void ReplaceOrAppend(Element& parent, const Element& added) {
			const str* name = added.Find(AndroidName);
			if (name && !name->empty()) {
				if (Element* existing = parent.FindChild(added.tag, *name)) {
					*existing = added;
					return;
				}
			}
			parent.children.push_back(added);
		}

		bool IsLauncher(const Element& activity) {
			for (const Element& filter : activity.children) {
				if (filter.tag != "intent-filter") {
					continue;
				}
				for (const Element& category : filter.children) {
					const str* name = category.Find(AndroidName);
					if (category.tag == "category" && name && *name == "android.intent.category.LAUNCHER") {
						return true;
					}
				}
			}
			return false;
		}

		Element Named(std::string_view tag, std::string_view name) {
			Element element;
			element.tag = str(tag);
			element.Set(AndroidName, name);
			return element;
		}

	} // anonymous namespace

	const str* Element::Find(std::string_view name) const {
		for (const auto& [key, value] : attributes) {
			if (key == name) {
				return &value;
			}
		}
		return nullptr;
	}

	void Element::Set(std::string_view name, std::string_view value) {
		for (auto& [key, existing] : attributes) {
			if (key == name) {
				existing = str(value);
				return;
			}
		}
		attributes.emplace_back(str(name), str(value));
	}

	void Element::Remove(std::string_view name) {
		std::erase_if(attributes, [name](const std::pair<str, str>& attribute) { return attribute.first == name; });
	}

	Element* Element::FindChild(std::string_view childTag, std::string_view androidName) {
		for (Element& child : children) {
			if (child.tag != childTag) {
				continue;
			}
			if (androidName.empty()) {
				return &child;
			}
			const str* name = child.Find(AndroidName);
			if (name && *name == androidName) {
				return &child;
			}
		}
		return nullptr;
	}

	bool Parse(std::string_view text, Element& out, str& error) {
		out = Element{};
		Parser parser(text, error);
		return parser.Parse(out);
	}

	str Write(const Element& root) {
		str out = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n";
		WriteElement(out, root, 0);
		return out;
	}

	str ScreenOrientationValue(std::string_view orientation, std::span<const str> allowed) {
		constexpr std::pair<std::string_view, std::string_view> FixedOrientations[] = {
			{"Portrait", "portrait"}, {"PortraitUpsideDown", "reversePortrait"}, {"LandscapeLeft", "landscape"}, {"LandscapeRight", "reverseLandscape"}};
		for (const auto& [name, value] : FixedOrientations) {
			if (orientation == name) {
				return str(value);
			}
		}
		auto has = [&allowed](std::string_view name) { return std::find(allowed.begin(), allowed.end(), name) != allowed.end(); };
		const bool portrait = has("Portrait");
		const bool upsideDown = has("PortraitUpsideDown");
		const bool left = has("LandscapeLeft");
		const bool right = has("LandscapeRight");
		if (static_cast<u32>(portrait) + static_cast<u32>(upsideDown) + static_cast<u32>(left) + static_cast<u32>(right) == 1) {
			for (const auto& [name, value] : FixedOrientations) {
				if (has(name)) {
					return str(value);
				}
			}
		}
		if (left && right && !portrait && !upsideDown) {
			return "userLandscape";
		}
		if (portrait && upsideDown && !left && !right) {
			return "userPortrait";
		}
		if (portrait && left && right && !upsideDown) {
			return "user";
		}
		return "fullUser";
	}

	bool Render(std::string_view fixedParts, const Input& input, str& out, str& error) {
		Element root;
		if (!Parse(fixedParts, root, error)) {
			error = "the engine's manifest parts are broken (" + error + ")";
			return false;
		}
		Element* application = root.tag == "manifest" ? root.FindChild("application") : nullptr;
		Element* activity = application ? application->FindChild("activity", PlayerActivity) : nullptr;
		if (!activity) {
			error = std::format("the engine's manifest parts have no <application> with {}", PlayerActivity);
			return false;
		}

		if (!input.gradle) {
			root.Set("package", input.packageName);
		}
		Vector<Element> declared{GetMemoryResource(MemTag::Editor)};
		for (const str& permission : input.permissions) {
			declared.push_back(Named("uses-permission", permission));
		}
		for (const str& feature : input.features) {
			Element element = Named("uses-feature", feature);
			element.Set("android:required", "true");
			declared.push_back(std::move(element));
		}
		root.children.insert(root.children.begin(), declared.begin(), declared.end());

		application = root.FindChild("application");
		if (input.icon) {
			application->Set("android:icon", "@mipmap/ic_launcher");
		}
		if (input.debuggable && !input.gradle) {
			application->Set("android:debuggable", "true");
		}
		if (input.gradle) {
			application->Remove("android:extractNativeLibs");
		}
		application->Set("android:resizeableActivity", input.resizable ? "true" : "false");
		activity = application->FindChild("activity", PlayerActivity);
		activity->Set("android:screenOrientation", ScreenOrientationValue(input.orientation, input.allowedOrientations));
		if (input.logFile) {
			Element logFile = Named("meta-data", "dev.shalltear.logFile");
			logFile.Set("android:value", "true");
			activity->children.push_back(std::move(logFile));
		}

		if (!input.additions.empty()) {
			Element additions;
			if (!Parse(input.additions, additions, error)) {
				error = std::format("'{}' {}", input.additionsName, error);
				return false;
			}
			if (additions.tag != "manifest") {
				error = std::format("'{}' must have a <manifest> root (it has <{}>)", input.additionsName, additions.tag);
				return false;
			}
			for (const auto& [name, value] : additions.attributes) {
				if (name == "package") {
					error = std::format("'{}' sets package. Set packageName in the build profile.", input.additionsName);
					return false;
				}
				root.Set(name, value);
			}
			for (const Element& child : additions.children) {
				if (child.tag != "application") {
					ReplaceOrAppend(root, child);
					continue;
				}
				Element* generated = root.FindChild("application");
				for (const auto& [name, value] : child.attributes) {
					generated->Set(name, value);
				}
				for (const Element& added : child.children) {
					const str* name = added.Find(AndroidName);
					if (added.tag != "activity" || !name || *name == PlayerActivity || !IsLauncher(added)) {
						ReplaceOrAppend(*generated, added);
						continue;
					}
					if (!input.gradle) {
						error = std::format("the activity '{}' in '{}' needs buildSystem Gradle (no Java of the project compiled by Direct).", *name,
											input.additionsName);
						return false;
					}
					Element* engine = generated->FindChild("activity", PlayerActivity);
					for (const auto& [attribute, value] : added.attributes) {
						engine->Set(attribute, value);
					}
				}
			}
		}

		out = Write(root);
		return true;
	}

	str FindLauncherActivity(std::string_view manifest) {
		Element root;
		str error;
		Element* application = Parse(manifest, root, error) ? root.FindChild("application") : nullptr;
		if (!application) {
			return {};
		}
		for (const Element& child : application->children) {
			const str* name = child.Find(AndroidName);
			if (child.tag == "activity" && name && IsLauncher(child)) {
				return *name;
			}
		}
		return {};
	}

	void CollectPackageDeclarations(std::span<const PackageOps::PackageManifest> catalogue, std::span<const PackageOps::ResolvedPackage> resolution,
									Vector<str>& permissions, Vector<str>& features) {
		for (std::string_view permission : CorePermissions) {
			AddUnique(permissions, permission);
		}
		Vector<str> games;
		PackageOps::SelectGamePackages(catalogue, resolution, games);
		for (const str& name : games) {
			const PackageOps::PackageManifest* manifest = PackageOps::FindPackage(catalogue, name);
			if (!manifest) {
				continue;
			}
			for (const str& permission : manifest->androidPermissions) {
				AddUnique(permissions, permission);
			}
			for (const str& feature : manifest->androidFeatures) {
				AddUnique(features, feature);
			}
		}
	}

	str EscapeResourceText(std::string_view text) {
		str out;
		for (size_t index = 0; index < text.size(); ++index) {
			const char c = text[index];
			switch (c) {
			case '&':
				out += "&amp;";
				break;
			case '<':
				out += "&lt;";
				break;
			case '>':
				out += "&gt;";
				break;
			case '\\':
				out += "\\\\";
				break;
			case '\'':
				out += "\\'";
				break;
			case '"':
				out += "\\\"";
				break;
			case '\n':
				out += "\\n";
				break;
			case '\t':
				out += "\\t";
				break;
			case '@':
			case '?':
				if (index == 0) {
					out += '\\';
				}
				out += c;
				break;
			default:
				out += c;
				break;
			}
		}
		return out;
	}

	str RenderStrings(std::string_view label) {
		return std::format("<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<resources>\n\t<string name=\"app_name\">{}</string>\n</resources>\n",
						   EscapeResourceText(label));
	}

	str RenderIconColors(std::string_view background) {
		return std::format("<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<resources>\n\t<color name=\"ic_launcher_background\">{}</color>\n</resources>\n",
						   background.empty() ? std::string_view("@android:color/white") : background);
	}

	str RenderAdaptiveIcon() {
		return "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
			   "<adaptive-icon xmlns:android=\"http://schemas.android.com/apk/res/android\">\n"
			   "\t<background android:drawable=\"@color/ic_launcher_background\" />\n"
			   "\t<foreground android:drawable=\"@mipmap/ic_launcher_foreground\" />\n"
			   "\t<monochrome android:drawable=\"@mipmap/ic_launcher_monochrome\" />\n"
			   "</adaptive-icon>\n";
	}

	str RenderAssetPack(std::string_view packageName, std::string_view module) {
		return std::format("<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
						   "<manifest xmlns:android=\"http://schemas.android.com/apk/res/android\"\n"
						   "\txmlns:dist=\"http://schemas.android.com/apk/distribution\"\n"
						   "\tpackage=\"{}\" split=\"{}\">\n"
						   "\t<dist:module dist:type=\"asset-pack\">\n"
						   "\t\t<dist:fusing dist:include=\"true\" />\n"
						   "\t\t<dist:delivery>\n"
						   "\t\t\t<dist:install-time />\n"
						   "\t\t</dist:delivery>\n"
						   "\t</dist:module>\n"
						   "</manifest>\n",
						   packageName, module);
	}

	bool IsColor(std::string_view value) {
		if ((value.size() != 7 && value.size() != 9) || value[0] != '#') {
			return false;
		}
		return value.find_first_not_of("0123456789abcdefABCDEF", 1) == std::string_view::npos;
	}

} // namespace Shalltear::AndroidManifest
