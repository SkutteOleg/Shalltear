using System.Collections.Immutable;
using Microsoft.CodeAnalysis;
using Microsoft.CodeAnalysis.Diagnostics;
using Microsoft.CodeAnalysis.Operations;

namespace Shalltear.Generators;

[DiagnosticAnalyzer(LanguageNames.CSharp)]
public sealed class AndroidLibraryAnalyzer : DiagnosticAnalyzer {
	static readonly DiagnosticDescriptor _needsOpenSSL = new(
		"SLT2004", "Library needs OpenSSL on Android", "'{0}' needs OpenSSL, which Android doesn't have ({1})", "Shalltear", DiagnosticSeverity.Warning, true);

	public override ImmutableArray<DiagnosticDescriptor> SupportedDiagnostics => ImmutableArray.Create(_needsOpenSSL);

	public override void Initialize(AnalysisContext context) {
		context.ConfigureGeneratedCodeAnalysis(GeneratedCodeAnalysisFlags.None);
		context.EnableConcurrentExecution();
		context.RegisterCompilationStartAction(start => {
			if (!start.Options.AnalyzerConfigOptionsProvider.GlobalOptions.TryGetValue("build_property.ShalltearAndroidTarget", out string? android) ||
				android != "true") {
				return;
			}
			start.RegisterOperationAction(Check, OperationKind.ObjectCreation, OperationKind.Invocation, OperationKind.PropertyReference,
										  OperationKind.FieldReference, OperationKind.MethodReference);
		});
	}

	static void Check(OperationAnalysisContext context) {
		ITypeSymbol? type = context.Operation switch {
			IObjectCreationOperation creation => creation.Type,
			IInvocationOperation invocation => invocation.TargetMethod.ContainingType,
			IMemberReferenceOperation member => member.Member.ContainingType,
			_ => null
		};
		string? advice = Advice(type?.ContainingNamespace?.ToDisplayString());
		if (type != null && advice != null) {
			context.ReportDiagnostic(Diagnostic.Create(_needsOpenSSL, context.Operation.Syntax.GetLocation(), type.ToDisplayString(), advice));
		}
	}

	static string? Advice(string? space) {
		if (space == null) {
			return null;
		}
		if (space == "System.Security.Cryptography" || space.StartsWith("System.Security.Cryptography.")) {
			return "use a managed-only library or move it to C++";
		}
		if (space == "System.Net.Http" || space.StartsWith("System.Net.Http.")) {
			return "use NetHTTP.Send, served by Android's HTTP stack";
		}
		return null;
	}
}
