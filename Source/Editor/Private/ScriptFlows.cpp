#include "ScriptFlows.h"

#include "Shalltear/Core/Log.h"
#include "Shalltear/Core/Memory.h"
#include "Shalltear/Core/UI/UISystem.h"
#include "Shalltear/Core/UI/Widgets.h"

#include "Shalltear/Editor/CompileService.h"
#include "Shalltear/Editor/CppToolchain.h"
#include "Shalltear/Editor/EditorTheme.h"
#include "Shalltear/Editor/PackageOps.h"
#include "Shalltear/Editor/ProjectOps.h"
#include "Shalltear/Editor/ScriptLanguageOps.h"
#include "Shalltear/Editor/ScriptProjectOps.h"

#include "GameModuleHost.h"
#include "PackageHost.h"

#include <functional>
#include <memory>

namespace Shalltear::ScriptFlows {

	namespace {

		Color TextDim() { return EditorTheme::GetColor(EditorTheme::ColorToken::TextDim); }
		Color TextNormal() { return EditorTheme::GetColor(EditorTheme::ColorToken::Text); }

		UI::ElementHandle BeginShellPopupCard(UI::Context& context) {
			UI::ElementHandle card = context.CreateElement();
			UI::Style style;
			style.minWidth = UI::Length::Pixel(420.0f);
			context.SetStyle(card, style);
			context.AddClass(card, EditorTheme::Class::PopupCard);
			UI::Context* contextPtr = &context;
			context.Events(card).onPopupClosed = [contextPtr, card]() {
				contextPtr->DestroyElementNextUpdate(card);
			};
			return card;
		}

		UI::ElementHandle AddShellPopupLine(UI::Context& context, UI::ElementHandle card, std::string_view text,
											f32 fontSizePx, Color color) {
			UI::ElementHandle line = context.CreateElement();
			context.AppendChild(card, line);
			UI::Style style;
			style.margin = {0.0f, 0.0f, 0.0f, 6.0f};
			context.SetStyle(line, style);
			context.SetText(line, UISystem::GetDefaultFont(), fontSizePx, color, text);
			return line;
		}

		UI::ElementHandle AddShellPopupField(UI::Context& context, UI::ElementHandle card,
											 std::string_view label, const str& initialText) {
			AddShellPopupLine(context, card, label, 11.5f, TextDim());
			UI::Widgets::TextFieldDesc desc;
			desc.text = initialText;
			desc.font = UISystem::GetDefaultFont();
			desc.fontSizePx = EditorTheme::GetMetric(EditorTheme::MetricToken::FontRow);
			UI::ElementHandle field = UI::Widgets::TextField(context, card, desc);
			UI::Style style = context.GetStyle(field);
			style.margin = {0.0f, 0.0f, 0.0f, 10.0f};
			context.SetStyle(field, style);
			return field;
		}

		UI::ElementHandle AddShellButtonRow(UI::Context& context, UI::ElementHandle card) {
			UI::ElementHandle row = context.CreateElement();
			context.AppendChild(card, row);
			UI::Style style;
			style.flexDirection = UI::FlexDirection::Row;
			style.justifyContent = UI::Align::End;
			style.margin = {0.0f, 8.0f, 0.0f, 0.0f};
			context.SetStyle(row, style);
			return row;
		}

		// close the popup first (it owns the callback storage)
		void AddShellPopupButton(UI::Context& context, UI::ElementHandle row, UI::ElementHandle card,
								 std::string_view label, std::function<void()> action, bool isDefault = false) {
			UI::Widgets::ButtonDesc desc;
			desc.label = label;
			desc.font = UISystem::GetDefaultFont();
			desc.fontSizePx = EditorTheme::GetMetric(EditorTheme::MetricToken::FontRow);
			if (isDefault) {
				desc.defaultForPopup = card;
			}
			UI::Context* contextPtr = &context;
			desc.onClick = [contextPtr, card, action = std::move(action)]() {
				contextPtr->ClosePopup(card);
				if (action) {
					action();
				}
			};
			UI::ElementHandle button = UI::Widgets::Button(context, row, desc);
			UI::Style style = context.GetStyle(button);
			style.margin = {6.0f, 0.0f, 0.0f, 0.0f};
			context.SetStyle(button, style);
		}

		constexpr UI::PopupFlags DIALOG_FLAGS =
			UI::PopupFlags::NoOutsideDismiss | UI::PopupFlags::Center | UI::PopupFlags::Scrim;

		struct LanguagesState {
			Vector<PackageOps::PackageManifest> catalogue;
			Vector<ScriptLanguageOps::Language> languages{GetMemoryResource(MemTag::Editor)};
			Vector<u32> choices{GetMemoryResource(MemTag::Editor)};
			u32 current = 0;
			u32 selected = 0;
			str projectPath;
			UI::ElementHandle explanation;
			UI::ElementHandle applyLabel;
		};

		void DescribeLanguageChange(const LanguagesState& state, u32 wanted, Vector<str>& lines, bool& restart) {
			lines.clear();
			restart = false;
			if (wanted == state.current) {
				lines.emplace_back("No change.");
				return;
			}
			for (size_t index = 0; index < state.languages.size() && index < 32; ++index) {
				const u32 bit = 1u << index;
				const bool on = (wanted & bit) != 0;
				if (on == ((state.current & bit) != 0)) {
					continue;
				}
				const ScriptLanguageOps::Language& language = state.languages[index];
				lines.push_back(language.name + (on ? " is turned on." : " is turned off."));
				if (!language.packageName.empty()) {
					restart = true;
					if (!on) {
						lines.push_back(language.name + " scripts stay as they are (not compiled or loaded).");
					}
					continue;
				}
				if (!on) {
					restart = true;
					lines.emplace_back("Source/ and CMakeLists.txt stay as they are (not compiled or loaded).");
				} else if (!ScriptProjectOps::HasScriptFiles(state.projectPath)) {
					lines.emplace_back("Writes CMakeLists.txt, the presets and Source/ into this project.");
				}
			}
			if (restart) {
				lines.emplace_back("Applies after a restart.");
			}
		}

		void ExplainLanguages(UI::Context& context, const LanguagesState& state) {
			if (!context.IsAlive(state.explanation)) {
				return;
			}
			context.ClearChildren(state.explanation);
			Vector<str> lines{GetMemoryResource(MemTag::Editor)};
			bool restart = false;
			DescribeLanguageChange(state, state.choices[state.selected], lines, restart);
			for (const str& line : lines) {
				AddShellPopupLine(context, state.explanation, line, 11.5f, TextDim());
			}
			if (context.IsAlive(state.applyLabel)) {
				context.SetTextString(state.applyLabel, restart ? "Apply + Restart" : "Apply");
			}
		}

		void ApplyLanguages(const LanguagesState& state, const std::function<void()>& onRestart) {
			const u32 wanted = state.choices[state.selected];
			if (wanted == state.current) {
				return;
			}
			ScriptProjectOps::ScaffoldOptions options;
			options.sdkRoot = ScriptProjectOps::GetSDKRoot();
			options.editorExecutable = ScriptProjectOps::GetEditorExecutablePath();
			if (const PackageHost* packages = PackageHost::GetActive()) {
				options.enabledPackages = packages->GetGamePackageNames();
			}
			ScriptLanguageOps::LanguageChange change;
			ScriptLanguageOps::SetProjectChoice(state.catalogue, state.languages, wanted, options, change);
			for (const str& written : change.written) {
				SLT_LOG_INFO("Editor", "wrote {}", written);
			}
			GameModuleHost* moduleHost = GameModuleHost::GetActive();
			if (moduleHost && ScriptProjectOps::HasScriptProject(state.projectPath)) {
				moduleHost->RearmScriptProject();
				moduleHost->RequestCompile();
			}
			if (change.restart && onRestart) {
				onRestart();
			}
		}

	} // anonymous namespace

	str NewComponentTitle(std::string_view language) {
		return "New " + str(language) + " Component";
	}

	void OpenToolchainPopup(UI::Context& context) {
		UI::ElementHandle card = BeginShellPopupCard(context);
		AddShellPopupLine(context, card, "Toolchain", 14.0f, TextNormal());

		CompileService* compileService = CompileService::GetActive();
		CppToolchain::ToolchainInfo info = compileService ? compileService->GetToolchain()
														  : CppToolchain::Discover();
		str described = CppToolchain::Describe(info);
		size_t start = 0;
		while (start <= described.size()) {
			size_t end = described.find('\n', start);
			if (end == str::npos) {
				end = described.size();
			}
			AddShellPopupLine(context, card, std::string_view(described).substr(start, end - start), 11.5f, TextDim());
			start = end + 1;
		}

		UI::ElementHandle buttons = AddShellButtonRow(context, card);
		AddShellPopupButton(context, buttons, card, "Close", {}, true);
		context.OpenPopup(card, {}, DIALOG_FLAGS);
	}

	void OpenLanguagesPopup(UI::Context& context, std::function<void()> onRestart) {
		auto state = std::make_shared<LanguagesState>();
		Vector<str> diagnostics;
		PackageOps::LoadBuiltInCatalogue(state->catalogue, diagnostics);
		ScriptLanguageOps::ListLanguages(state->catalogue, state->languages);
		ScriptLanguageOps::ListChoices(static_cast<u32>(state->languages.size()), state->choices);
		state->current = ScriptLanguageOps::GetProjectChoice(state->languages);
		state->projectPath = ProjectOps::GetMountedProjectPath();

		UI::ElementHandle card = BeginShellPopupCard(context);
		AddShellPopupLine(context, card, "Scripting Languages", 14.0f, TextNormal());

		Vector<str> labels{GetMemoryResource(MemTag::Editor)};
		for (u32 index = 0; index < state->choices.size(); ++index) {
			labels.push_back(ScriptLanguageOps::DescribeChoice(state->languages, state->choices[index]));
			if (state->choices[index] == state->current) {
				state->selected = index;
			}
		}
		Vector<std::string_view> views{GetMemoryResource(MemTag::Editor)};
		for (const str& label : labels) {
			views.push_back(label);
		}

		UI::Context* contextPtr = &context;
		UI::Widgets::DropdownDesc dropdown;
		dropdown.items = {views.data(), views.size()};
		dropdown.selected = state->selected;
		dropdown.font = UISystem::GetDefaultFont();
		dropdown.fontSizePx = EditorTheme::GetMetric(EditorTheme::MetricToken::FontRow);
		dropdown.onSelect = [contextPtr, state](u32 index) {
			state->selected = index;
			ExplainLanguages(*contextPtr, *state);
		};
		UI::Widgets::DropdownParts parts = UI::Widgets::Dropdown(context, card, dropdown);
		UI::Style dropdownStyle = context.GetStyle(parts.root);
		dropdownStyle.margin = {0.0f, 0.0f, 0.0f, 10.0f};
		context.SetStyle(parts.root, dropdownStyle);

		state->explanation = context.CreateElement();
		context.AppendChild(card, state->explanation);
		UI::Style explanationStyle;
		explanationStyle.flexDirection = UI::FlexDirection::Column;
		context.SetStyle(state->explanation, explanationStyle);

		UI::ElementHandle buttons = AddShellButtonRow(context, card);
		AddShellPopupButton(context, buttons, card, "Cancel", {});
		UI::Widgets::ButtonDesc apply;
		apply.label = "Apply";
		apply.font = UISystem::GetDefaultFont();
		apply.fontSizePx = EditorTheme::GetMetric(EditorTheme::MetricToken::FontRow);
		apply.defaultForPopup = card;
		apply.onClick = [contextPtr, card, state, onRestart = std::move(onRestart)]() {
			contextPtr->ClosePopup(card);
			ApplyLanguages(*state, onRestart);
		};
		UI::ElementHandle applyButton = UI::Widgets::Button(context, buttons, apply);
		UI::Style applyStyle = context.GetStyle(applyButton);
		applyStyle.margin = {6.0f, 0.0f, 0.0f, 0.0f};
		context.SetStyle(applyButton, applyStyle);
		state->applyLabel = context.MakeHandle(context.GetElement(applyButton)->firstChild);

		ExplainLanguages(context, *state);
		context.OpenPopup(card, {}, DIALOG_FLAGS);
	}

	void OpenCreateComponentPopup(UI::Context& context) {
		GameModuleHost* moduleHost = GameModuleHost::GetActive();
		str projectPath = ProjectOps::GetMountedProjectPath();

		UI::ElementHandle card = BeginShellPopupCard(context);
		AddShellPopupLine(context, card, NewComponentTitle("C++"), 14.0f, TextNormal());
		AddShellPopupLine(context, card, ScriptProjectOps::GetSourceDirectory(projectPath), 11.0f, TextDim());

		UI::ElementHandle nameField = AddShellPopupField(context, card, "Class name", "NewComponent");
		UI::ElementHandle folderField = AddShellPopupField(context, card, "Folder (inside Source/, optional)", "");

		UI::Context* contextPtr = &context;
		UI::ElementHandle buttons = AddShellButtonRow(context, card);
		AddShellPopupButton(context, buttons, card, "Cancel", {});
		AddShellPopupButton(context, buttons, card, "Create", [contextPtr, nameField, folderField, projectPath, moduleHost]() {
			str className = contextPtr->GetTextString(nameField);
			str folder = contextPtr->GetTextString(folderField);
			ScriptProjectOps::ScaffoldResult result;
			if (!ScriptProjectOps::CreateComponentSource(projectPath, folder, className, result)) {
				SLT_LOG_ERROR("Editor", "couldn't create '{}' (invalid name, or the files already exist)", className);
				return;
			}
			for (const str& written : result.written) {
				SLT_LOG_INFO("Editor", "wrote {}", written);
			}
			if (!result.written.empty()) {
				ScriptProjectOps::OpenInExternalEditor(projectPath, moduleHost ? moduleHost->GetExternalEditorCommand() : str{},
													   projectPath + "/" + result.written[0], 1, 1);
			}
			if (moduleHost) {
				moduleHost->RequestCompile();
			} }, true);
		context.OpenPopup(card, {}, DIALOG_FLAGS);
		context.SetFocus(nameField);
	}

} // namespace Shalltear::ScriptFlows
