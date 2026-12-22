using Shalltear.Editor;
using Shalltear.Interop;

namespace Shalltear.Conformance;

static class EditorProbe {
	[EditorLoad]
	internal static void Loaded() {
		BindingProbe.Record("editor load");
	}

	[ConformanceTest]
	internal static void AddsAMenuItem() {
		EditorMenusMenuItemDesc item = new() { Label = "Probe Item", Shortcut = "Ctrl+9" };
		item.SetOnSelect(static context => BindingProbe.Record("probe item selected"));
		item.SetIsEnabled(static () => true);
		Check.True(EditorMenus.Register("Probe", item), "registered");
	}

	[ConformanceTest]
	internal static void RegistersASceneViewTool() {
		SceneViewToolsToolDesc tool = new() { Name = "Probe Tool", Tooltip = "Probe", Component = new StringHash("Light") };
		tool.AddMode(new SceneViewToolsModeDesc { Name = "First", Tooltip = "First mode" });
		tool.AddMode(new SceneViewToolsModeDesc { Name = "Second", SeparatorBefore = true });
		Check.Equal(2u, tool.ModeCount);
		tool.SetActivate(static (targets, mode) => BindingProbe.Record($"activate {targets.Length} {mode}"));
		tool.SetPointer(static pointerEvent => {
			BindingProbe.Record($"pointer {pointerEvent.Kind}");
			return pointerEvent.Kind == SceneViewToolsPointerKind.Press;
		});
		tool.SetKey(static (key, shift, control) => {
			BindingProbe.Record($"key {key}");
			return key == Key.F;
		});
		Check.True(SceneViewTools.Register(tool), "registered");
	}

	[ConformanceTest]
	internal static void CommandReportsMemory() {
		using EditorCommandProxy command = new();
		Check.Equal(0UL, command.Base.MemoryBytes);
		command.SetGetMemoryBytes(static () => 1000);
		Check.Equal(1000UL, command.Base.MemoryBytes);
	}

	[ConformanceTest]
	internal static void ForgetDropsMatchingCommands() {
		using EditorCommandProxy stale = new();
		stale.SetGetLabel(static () => "Stale");
		using EditorCommandProxy kept = new();
		kept.SetGetLabel(static () => "Kept");
		UndoSystem.Push(stale.Base);
		UndoSystem.Push(kept.Base);
		Check.Equal(2U, UndoSystem.UndoDepth);
		Check.Equal(1U, UndoSystem.Forget(static command => command.Label == "Stale"));
		Check.Equal(1U, UndoSystem.UndoDepth);
		Check.Equal("Kept", UndoSystem.UndoLabel);
		UndoSystem.Clear();
	}

	[ConformanceTest]
	internal static void PushesUnderARun() {
		ulong clears = EditorConsole.ClearCount;
		ulong run = EditorConsole.BeginRun();
		Check.True(run != 0, "no run begun");
		using ConsoleOrigin origin = new() { File = "Probe.cs", Line = 3 };
		EditorConsole.Push(LogLevel.Error, "Probe", "probe error", origin, run);
		EditorConsole.Push(LogLevel.Info, "Probe", "probe note", origin, run);
		EditorConsole.Clear();
		Check.Equal(clears + 1, EditorConsole.ClearCount);
		EditorConsole.ReadSince(0, out ConsoleEntry[] entries);
		bool error = false;
		foreach (ConsoleEntry entry in entries) {
			Check.True(entry.Message != "probe note", "note cleared");
			if (entry.Message == "probe error") {
				error = true;
				Check.Equal(false, entry.FromEngine);
			}
		}
		Check.True(error, "run error cleared");
	}

	[ConformanceTest]
	internal static void BuildContextTakesToolchainCompiler() {
		BuildContext context = new();
		Check.Equal(true, context.UseEditorCompiler);
		context.UseEditorCompiler = false;
		Check.Equal(false, context.UseEditorCompiler);
	}

	[ConformanceTest]
	internal static void BuildContextTakesDefaultCompression() {
		BuildContext context = new();
		Check.Equal("", context.DefaultCompressionMethod);
		context.DefaultCompressionMethod = "LZ4HC";
		Check.Equal("LZ4HC", context.DefaultCompressionMethod);
	}

	[ConformanceTest]
	internal static void CookSourceTakesItsReferenceRule() {
		CookOpsPakAssetSource source = new();
		Check.Equal(false, source.ReferencesNotedOnly);
		source.ReferencesNotedOnly = true;
		Check.Equal(true, source.ReferencesNotedOnly);
	}

	[ConformanceTest]
	internal static void BuildTargetAsksForTextureFamilies() {
		using BuildTargetProxy target = new();
		using ResolvedProfile profile = new();
		Check.True(target.Base.UsesTextureFamily(profile, TextureFamily.Desktop), "desktop not asked for by default");
		Check.True(!target.Base.UsesTextureFamily(profile, TextureFamily.Mobile), "mobile asked for by default");
		target.SetUsesTextureFamily(static (asked, family) => true);
		Check.True(target.Base.UsesTextureFamily(profile, TextureFamily.Mobile), "handler not asked");
	}

	[ConformanceTest]
	internal static void RegistersAPanel() {
		TypeInfo? type = EditorPanelProxy.Register(
			"Conformance.ProbePanel",
			static panel => {
				BindingProbe.Record("panel wired");
				panel.SetGetTitleBase(static () => "Probe");
				panel.SetOnBuildContent(static (context, root) => BindingProbe.Record("panel built"));
			},
			static builder => builder.AddAttribute("EditorPanelName", Variant.From("Probe Panel")));
		Check.True(type is not null, "registered");
	}

	[ConformanceTest]
	internal static void FieldNamesItsType() {
		StringHash light = new("Light");
		Check.Equal("None (Light)", ObjectField.GetCaption(default, light, ""));
		Check.Equal("None (sun)", ObjectField.GetCaption(default, light, "None (sun)"));
		using ObjectFieldDesc field = new() { Type = light, Placeholder = "None (sun)" };
		Check.Equal(light, field.Type);
		Check.Equal("None (sun)", field.Placeholder);
	}

	[ConformanceTest]
	internal static void RegistersAFieldPanel() {
		TypeInfo? type = EditorPanelProxy.Register(
			"Conformance.FieldPanel",
			static panel => panel.SetOnBuildContent(static (context, root) => {
				StringHash light = new("Light");
				using ObjectFieldDesc field = new() { Type = light, Placeholder = "None (sun)" };
				ObjectFieldParts parts = ObjectField.Build(context, root, field);
				BindingProbe.Record(context.GetTextString(parts.caption));
				ObjectField.SetTarget(context, parts, new EditorPingTarget { objectValue = 0x7FFFFFFFFFFF }, light, "");
				BindingProbe.Record(context.GetTextString(parts.caption));
			}),
			null);
		Check.True(type is not null, "registered");
	}
}
