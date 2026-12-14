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
}
