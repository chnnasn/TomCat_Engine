using System.Collections.Immutable;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Text.Json.Serialization;
using Microsoft.CodeAnalysis;
using Microsoft.CodeAnalysis.CSharp;
using Microsoft.CodeAnalysis.CSharp.Syntax;
using Microsoft.CodeAnalysis.Text;

namespace TomCat.ScriptGenerator;

[Generator(LanguageNames.CSharp)]
public sealed partial class ScriptGenerator : IIncrementalGenerator
{
    private const string BehaviourMetadataName = "TomCat.MonoBehaviour";

    private static readonly DiagnosticDescriptor InvalidSceneReference = Error("TCG013",
        "Invalid scene reference", "Field '{0}' requires Entity or GameObject and concrete script component types");
    private static readonly DiagnosticDescriptor MissingAssets = Error("TCG001",
        "ScriptAssets.json is missing",
        "The project must provide exactly one ScriptAssets.json AdditionalFile");
    private static readonly DiagnosticDescriptor InvalidAssets = Error("TCG002",
        "ScriptAssets.json is invalid", "ScriptAssets.json is invalid: {0}");
    private static readonly DiagnosticDescriptor UnmappedScript = Error("TCG003",
        "Script has no AssetHandle", "MonoBehaviour '{0}' is not mapped in ScriptAssets.json");
    private static readonly DiagnosticDescriptor MultipleScripts = Error("TCG004",
        "Only one script is allowed per file", "Source file '{0}' contains {1} MonoBehaviour types");
    private static readonly DiagnosticDescriptor FileNameMismatch = Error("TCG005",
        "Script file and class names differ", "Script class '{0}' must be declared in '{0}.cs'");
    private static readonly DiagnosticDescriptor InvalidScriptType = Error("TCG006",
        "Script type is not mountable",
        "Script '{0}' must be top-level, non-abstract, non-generic, and declared in one source file");
    private static readonly DiagnosticDescriptor MissingConstructor = Error("TCG007",
        "Script needs a parameterless constructor", "Script '{0}' must have a parameterless constructor");
    private static readonly DiagnosticDescriptor UnsupportedField = Error("TCG008",
        "Serialized field type is unsupported",
        "Serialized field '{0}.{1}' has unsupported type '{2}'. Supported types are bool, int, long, float, double, string, enums, Vector2/3/4, Color, Entity and AssetRef<T>; mark the field [NonSerialized] or make it non-public if it should not be saved.");
    private static readonly DiagnosticDescriptor DelegateField = Error("TCG012",
        "Delegate fields cannot be serialized",
        "Field '{0}.{1}' has delegate type '{2}', which scenes cannot store. Declare it as an event ('public event {2} {1};'), mark it [NonSerialized], or make it non-public. To wire callbacks in the editor, expose a public void method instead.");
    private static readonly DiagnosticDescriptor DuplicateAsset = Error("TCG009",
        "Duplicate script AssetHandle", "AssetHandle {0} maps to more than one MonoBehaviour");
    private static readonly DiagnosticDescriptor UnsupportedAssetMarker = Error("TCG010",
        "AssetRef marker type is unsupported",
        "Serialized field '{0}.{1}' uses unsupported AssetRef marker '{2}'; use a built-in TomCat asset marker");

    public void Initialize(IncrementalGeneratorInitializationContext context)
    {
        IncrementalValueProvider<ImmutableArray<AdditionalText>> assets = context.AdditionalTextsProvider
            .Where(static file => string.Equals(Path.GetFileName(file.Path), "ScriptAssets.json",
                StringComparison.OrdinalIgnoreCase))
            .Collect();
        IncrementalValueProvider<(Compilation Left, ImmutableArray<AdditionalText> Right)> input =
            context.CompilationProvider.Combine(assets);
        context.RegisterSourceOutput(input, static (production, value) =>
            Execute(value.Left, value.Right, production));
    }

    private static void Execute(Compilation compilation, ImmutableArray<AdditionalText> assetFiles,
        SourceProductionContext context)
    {
        if (assetFiles.Length != 1)
        {
            context.ReportDiagnostic(Diagnostic.Create(MissingAssets, Location.None));
            EmitManifest(context, []);
            return;
        }

        Dictionary<string, ulong> assets;
        try
        {
            assets = ParseAssets(assetFiles[0], context.CancellationToken);
        }
        catch (Exception exception)
        {
            context.ReportDiagnostic(Diagnostic.Create(InvalidAssets, Location.None, exception.Message));
            EmitManifest(context, []);
            return;
        }

        INamedTypeSymbol? behaviour = compilation.GetTypeByMetadataName(BehaviourMetadataName);
        if (behaviour is null)
        {
            context.ReportDiagnostic(Diagnostic.Create(InvalidAssets, Location.None,
                $"the compilation does not reference {BehaviourMetadataName}"));
            EmitManifest(context, []);
            return;
        }

        var candidatesByTree = new Dictionary<SyntaxTree, List<INamedTypeSymbol>>();
        var seenSymbols = new HashSet<INamedTypeSymbol>(SymbolEqualityComparer.Default);
        foreach (SyntaxTree tree in compilation.SyntaxTrees)
        {
            SemanticModel model = compilation.GetSemanticModel(tree);
            foreach (ClassDeclarationSyntax declaration in tree.GetRoot(context.CancellationToken)
                         .DescendantNodes().OfType<ClassDeclarationSyntax>())
            {
                if (model.GetDeclaredSymbol(declaration, context.CancellationToken) is not INamedTypeSymbol symbol ||
                    !seenSymbols.Add(symbol) || !DerivesFrom(symbol, behaviour))
                    continue;
                if (!candidatesByTree.TryGetValue(tree, out List<INamedTypeSymbol>? list))
                    candidatesByTree.Add(tree, list = []);
                list.Add(symbol);
            }
        }

        var manifests = new List<ManifestScript>();
        var usedAssets = new HashSet<ulong>();
        foreach ((SyntaxTree tree, List<INamedTypeSymbol> candidates) in candidatesByTree)
        {
            string fileName = Path.GetFileName(tree.FilePath);
            if (candidates.Count != 1)
            {
                context.ReportDiagnostic(Diagnostic.Create(MultipleScripts,
                    candidates[0].Locations.FirstOrDefault(), fileName, candidates.Count));
                continue;
            }

            INamedTypeSymbol script = candidates[0];
            Location location = script.Locations.FirstOrDefault() ?? Location.None;
            ulong assetHandle = FindAssetHandle(tree.FilePath, assets);
            if (assetHandle == 0)
            {
                context.ReportDiagnostic(Diagnostic.Create(UnmappedScript, location,
                    script.ToDisplayString()));
                continue;
            }
            if (!usedAssets.Add(assetHandle))
            {
                context.ReportDiagnostic(Diagnostic.Create(DuplicateAsset, location, assetHandle));
                continue;
            }

            if (script.IsAbstract || script.IsGenericType || script.ContainingType is not null ||
                script.DeclaringSyntaxReferences.Length != 1)
            {
                context.ReportDiagnostic(Diagnostic.Create(InvalidScriptType, location,
                    script.ToDisplayString()));
                continue;
            }
            if (!string.Equals(Path.GetFileNameWithoutExtension(tree.FilePath), script.Name,
                    StringComparison.Ordinal))
            {
                context.ReportDiagnostic(Diagnostic.Create(FileNameMismatch, location, script.Name));
                continue;
            }
            if (!script.InstanceConstructors.Any(static constructor =>
                    !constructor.IsStatic && constructor.Parameters.Length == 0))
            {
                context.ReportDiagnostic(Diagnostic.Create(MissingConstructor, location,
                    script.ToDisplayString()));
                continue;
            }

            List<ManifestField> fields = BuildFields(script, behaviour, assetHandle, context);
            manifests.Add(new ManifestScript
            {
                AssetHandle = assetHandle,
                TypeName = script.ToDisplayString(SymbolDisplayFormat.CSharpErrorMessageFormat),
                ExecutionOrder = ReadExecutionOrder(script),
                DisallowMultiple = HasAttribute(script, "TomCat.DisallowMultipleComponentAttribute"),
                Lifecycle = ReadLifecycle(script, context),
                Methods = BuildEventMethods(script),
                Fields = fields
            });
        }

        manifests.Sort(static (left, right) => left.AssetHandle.CompareTo(right.AssetHandle));

        // E4: Discover concrete ScriptableObject types and [CreateAssetMenu] metadata.
        List<ManifestDataAsset>? dataAssets = null;
        INamedTypeSymbol? soBase = compilation.GetTypeByMetadataName("TomCat.ScriptableObject");
        if (soBase is not null)
        {
            var seenSo = new HashSet<INamedTypeSymbol>(SymbolEqualityComparer.Default);
            foreach (SyntaxTree tree in compilation.SyntaxTrees)
            {
                SemanticModel model = compilation.GetSemanticModel(tree);
                foreach (ClassDeclarationSyntax declaration in tree.GetRoot(context.CancellationToken)
                             .DescendantNodes().OfType<ClassDeclarationSyntax>())
                {
                    if (model.GetDeclaredSymbol(declaration, context.CancellationToken) is not INamedTypeSymbol symbol ||
                        !seenSo.Add(symbol) || !DerivesFrom(symbol, soBase) ||
                        symbol.IsAbstract || symbol.IsGenericType || symbol.ContainingType is not null)
                        continue;
                    if (!symbol.InstanceConstructors.Any(static c => !c.IsStatic && c.Parameters.Length == 0))
                        continue;
                    AttributeData? menuAttr = FindAttribute(symbol, "TomCat.CreateAssetMenuAttribute");
                    string? menuName = null;
                    string? fileName = null;
                    int order = 0;
                    if (menuAttr is not null)
                    {
                        foreach (KeyValuePair<string, TypedConstant> kv in menuAttr.NamedArguments)
                        {
                            if (kv.Key == "MenuName" && kv.Value.Value is string mn) menuName = mn;
                            else if (kv.Key == "FileName" && kv.Value.Value is string fn) fileName = fn;
                            else if (kv.Key == "Order" && kv.Value.Value is int ord) order = ord;
                        }
                    }
                    ulong soHandle = FindAssetHandle(tree.FilePath, assets);
                    dataAssets ??= [];
                    dataAssets.Add(new ManifestDataAsset
                    {
                        TypeName = symbol.ToDisplayString(SymbolDisplayFormat.CSharpErrorMessageFormat),
                        MenuName = menuName,
                        FileName = fileName,
                        Order = order,
                        Fields = BuildFields(symbol, behaviour, soHandle != 0 ? soHandle : 1UL, context)
                    });
                }
            }
            dataAssets?.Sort(static (a, b) =>
            {
                int cmp = a.Order.CompareTo(b.Order);
                return cmp != 0 ? cmp : string.Compare(a.TypeName, b.TypeName, StringComparison.Ordinal);
            });
        }

        EmitManifest(context, manifests, dataAssets);
    }

    private static Dictionary<string, ulong> ParseAssets(AdditionalText file,
        CancellationToken cancellationToken)
    {
        SourceText text = file.GetText(cancellationToken) ??
            throw new InvalidDataException("file could not be read");
        using JsonDocument document = JsonDocument.Parse(text.ToString());
        JsonElement root = document.RootElement;
        if (root.ValueKind != JsonValueKind.Object || root.GetProperty("version").GetUInt32() != 1)
            throw new InvalidDataException("version must be 1");
        JsonElement entries = root.GetProperty("assets");
        if (entries.ValueKind != JsonValueKind.Object)
            throw new InvalidDataException("assets must be an object mapping source paths to handles");

        var result = new Dictionary<string, ulong>(StringComparer.OrdinalIgnoreCase);
        var handles = new HashSet<ulong>();
        foreach (JsonProperty entry in entries.EnumerateObject())
        {
            string path = NormalizePath(entry.Name);
            ulong handle = entry.Value.GetUInt64();
            if (string.IsNullOrWhiteSpace(path) || handle == 0 || !result.TryAdd(path, handle) ||
                !handles.Add(handle))
                throw new InvalidDataException($"duplicate, empty, or zero mapping '{entry.Name}'");
        }
        return result;
    }

    private static ulong FindAssetHandle(string syntaxPath, Dictionary<string, ulong> assets)
    {
        string normalized = NormalizePath(syntaxPath);
        if (assets.TryGetValue(normalized, out ulong exact))
            return exact;
        ulong result = 0;
        foreach ((string path, ulong handle) in assets)
        {
            if (!normalized.EndsWith('/' + path, StringComparison.OrdinalIgnoreCase) &&
                !string.Equals(Path.GetFileName(normalized), Path.GetFileName(path),
                    StringComparison.OrdinalIgnoreCase))
                continue;
            if (result != 0)
                return 0;
            result = handle;
        }
        return result;
    }

    private static List<ManifestField> BuildFields(INamedTypeSymbol script, INamedTypeSymbol behaviour, ulong assetHandle,
        SourceProductionContext context)
    {
        var fields = new List<ManifestField>();
        foreach (IFieldSymbol field in script.GetMembers().OfType<IFieldSymbol>()
                     .OrderBy(static value => value.Locations.FirstOrDefault()?.SourceSpan.Start ?? int.MaxValue))
        {
            if (field.IsImplicitlyDeclared || field.IsStatic || field.IsConst || field.IsReadOnly ||
                HasAttribute(field, "System.NonSerializedAttribute"))
                continue;
            bool isPublic = field.DeclaredAccessibility == Accessibility.Public;
            if (!isPublic && !HasAttribute(field, "TomCat.SerializeFieldAttribute"))
                continue;

            if (TryGetAssetRefMarker(field.Type, out string assetMarker) &&
                !IsSupportedAssetMarker(assetMarker))
            {
                context.ReportDiagnostic(Diagnostic.Create(UnsupportedAssetMarker,
                    field.Locations.FirstOrDefault(), script.ToDisplayString(), field.Name,
                    assetMarker));
                continue;
            }
            if (field.Type.TypeKind == TypeKind.Delegate)
            {
                context.ReportDiagnostic(Diagnostic.Create(DelegateField,
                    field.Locations.FirstOrDefault(), script.ToDisplayString(), field.Name,
                    field.Type.ToDisplayString(SymbolDisplayFormat.MinimallyQualifiedFormat)));
                continue;
            }
            if (!TryGetFieldType(field.Type, behaviour, out string token, out string? typeName))
            {
                context.ReportDiagnostic(Diagnostic.Create(UnsupportedField,
                    field.Locations.FirstOrDefault(), script.ToDisplayString(), field.Name,
                    field.Type.ToDisplayString()));
                continue;
            }

            var reference = field.GetAttributes().FirstOrDefault(a =>
                a.AttributeClass?.ToDisplayString() == "TomCat.SceneReferenceAttribute");
            List<string>? referenceScripts = null;
            bool? referenceRequired = null;
            if (reference != null)
            {
                var types = reference.ConstructorArguments[0];
                if (token != "Entity" || types.IsNull || types.Values.Any(t =>
                    t.Value is not INamedTypeSymbol scriptType || scriptType.IsAbstract ||
                    scriptType.IsGenericType || !DerivesFrom(scriptType, behaviour)))
                {
                    context.ReportDiagnostic(Diagnostic.Create(InvalidSceneReference,
                        field.Locations.FirstOrDefault(), field.Name));
                    continue;
                }
                referenceScripts = types.Values.Select(t => ((INamedTypeSymbol)t.Value!)
                    .ToDisplayString(SymbolDisplayFormat.CSharpErrorMessageFormat)).ToList();
                referenceRequired = reference.NamedArguments.Any(a => a.Key == "Required" && a.Value.Value is true);
            }
            (float? minimum, float? maximum) = ReadRange(field);
            fields.Add(new ManifestField
            {
                Id = CreateFieldId(assetHandle, script, field.Name),
                Name = field.Name,
                Type = token,
                TypeName = typeName,
                IsPublic = isPublic,
                Hidden = HasAttribute(field, "TomCat.HideInInspectorAttribute"),
                Header = ReadStringArgument(field, "TomCat.HeaderAttribute"),
                Tooltip = ReadStringArgument(field, "TomCat.TooltipAttribute"),
                RangeMin = minimum,
                RangeMax = maximum,
                ReferenceScripts = referenceScripts,
                ReferenceRequired = referenceRequired,
                FormerNames = ReadFormerNames(field)
            });
        }
        return fields;
    }

	// UnityEvent-compatible callback surface: only public instance methods whose
	// complete signature is `void Method()` are offered to authoring tools.
	private static List<string> BuildEventMethods(INamedTypeSymbol script) => script
		.GetMembers().OfType<IMethodSymbol>()
		.Where(static method => !method.IsImplicitlyDeclared && !method.IsStatic
			&& method.MethodKind == MethodKind.Ordinary
			&& method.DeclaredAccessibility == Accessibility.Public
			&& !method.IsGenericMethod && method.Parameters.Length == 0
			&& method.ReturnsVoid)
		.OrderBy(static method => method.Locations.FirstOrDefault()?.SourceSpan.Start
			?? int.MaxValue)
		.Select(static method => method.Name)
		.Distinct(StringComparer.Ordinal)
		.ToList();

    private static bool TryGetFieldType(ITypeSymbol type, INamedTypeSymbol behaviour, out string token, out string? typeName)
    {
        typeName = null;
        token = type.SpecialType switch
        {
            SpecialType.System_Boolean => "Bool",
            SpecialType.System_Int32 => "Int32",
            SpecialType.System_Int64 => "Int64",
            SpecialType.System_Single => "Float",
            SpecialType.System_Double => "Double",
            SpecialType.System_String => "String",
            _ => string.Empty
        };
        if (!string.IsNullOrEmpty(token))
            return true;
        if (type.TypeKind == TypeKind.Enum)
        {
            token = "Enum";
            typeName = type.ToDisplayString(SymbolDisplayFormat.CSharpErrorMessageFormat);
            return true;
        }

        ITypeSymbol nonNull = type.WithNullableAnnotation(NullableAnnotation.NotAnnotated);
        string metadataName = nonNull.ToDisplayString(SymbolDisplayFormat.CSharpErrorMessageFormat);
        token = metadataName switch
        {
            "TomCat.Vector2" => "Vector2",
            "TomCat.Vector3" => "Vector3",
            "TomCat.Vector4" => "Vector4",
            "TomCat.Quaternion" => "Vector4",
            "TomCat.Color" => "Color",
            "TomCat.LayerMask" => "Int32",
            "TomCat.Entity" or "TomCat.GameObject" => "Entity",
            "TomCat.SceneAsset" => "AssetRef",
            "TomCat.PrefabAsset" => "AssetRef",
            "TomCat.SerializableEvent" => "Event",
            "TomCat.AnimationCurve" or "TomCat.Gradient" => "String",
            _ => string.Empty
        };
        if (!string.IsNullOrEmpty(token))
        {
            if (token == "AssetRef" || metadataName is "TomCat.Quaternion" or "TomCat.LayerMask")
                typeName = metadataName;
            else if (metadataName is "TomCat.AnimationCurve" or "TomCat.Gradient")
                typeName = "json:" + metadataName;
            return true;
        }
        if (TryGetAssetRefMarker(nonNull, out string assetMarker) &&
            IsSupportedAssetMarker(assetMarker))
        {
            token = "AssetRef";
            typeName = metadataName;
            return true;
        }
        // Direct component or MonoBehaviour references serialize as Entity UUIDs and resolve on bind.
        if (nonNull is INamedTypeSymbol namedSymbol)
        {
            if (DerivesFrom(namedSymbol, behaviour) ||
                namedSymbol.AllInterfaces.Any(static i => i.ToDisplayString() == "TomCat.IEntityComponent"))
            {
                token = "Entity";
                typeName = metadataName;
                return true;
            }
        }
        // Arrays (1D only), List<T>, and [Serializable] structs/classes serialize as structured JSON strings.
        if (nonNull is IArrayTypeSymbol { Rank: 1 } arrayType && IsJsonSerializableElement(arrayType.ElementType, behaviour))
        {
            token = "String";
            typeName = "json:" + metadataName;
            return true;
        }
        if (nonNull is INamedTypeSymbol { Name: "List", Arity: 1 } listType &&
            listType.ContainingNamespace.ToDisplayString() == "System.Collections.Generic" &&
            IsJsonSerializableElement(listType.TypeArguments[0], behaviour))
        {
            token = "String";
            typeName = "json:" + metadataName;
            return true;
        }
        if (nonNull is INamedTypeSymbol serializableType &&
            HasAttribute(serializableType, "System.SerializableAttribute") &&
            !serializableType.IsAbstract && !serializableType.IsGenericType)
        {
            token = "String";
            typeName = "json:" + metadataName;
            return true;
        }
        return false;
    }

    private static bool IsJsonSerializableElement(ITypeSymbol elementType, INamedTypeSymbol behaviour)
    {
        if (elementType.SpecialType is SpecialType.System_Boolean or SpecialType.System_Int32
            or SpecialType.System_Int64 or SpecialType.System_Single or SpecialType.System_Double
            or SpecialType.System_String || elementType.TypeKind == TypeKind.Enum)
            return true;
        ITypeSymbol nonNull = elementType.WithNullableAnnotation(NullableAnnotation.NotAnnotated);
        string name = nonNull.ToDisplayString(SymbolDisplayFormat.CSharpErrorMessageFormat);
        if (name is "TomCat.Vector2" or "TomCat.Vector3" or "TomCat.Vector4" or "TomCat.Quaternion"
            or "TomCat.Color" or "TomCat.LayerMask" or "TomCat.AnimationCurve" or "TomCat.Gradient"
            or "TomCat.SceneAsset" or "TomCat.PrefabAsset")
            return true;
        if (TryGetAssetRefMarker(nonNull, out string marker) && IsSupportedAssetMarker(marker))
            return true;
        if (nonNull is INamedTypeSymbol named && HasAttribute(named, "System.SerializableAttribute") && !named.IsAbstract && !named.IsGenericType && named.TypeKind is TypeKind.Class or TypeKind.Struct)
            return true;
        return false;
    }

    private static bool TryGetAssetRefMarker(ITypeSymbol type, out string markerName)
    {
        markerName = string.Empty;
        if (type is not INamedTypeSymbol { Name: "AssetRef", Arity: 1 } named ||
            named.ContainingNamespace.ToDisplayString() != "TomCat")
            return false;
        markerName = named.TypeArguments[0]
            .ToDisplayString(SymbolDisplayFormat.CSharpErrorMessageFormat);
        return true;
    }

    private static bool IsSupportedAssetMarker(string markerName) => markerName is
        "TomCat.Texture2DAsset" or
        "TomCat.ShaderAsset" or
        "TomCat.AudioAsset" or
        "TomCat.FontAsset" or
        "TomCat.MeshAsset" or
        "TomCat.MaterialAsset" or
        "TomCat.SceneAsset" or
        "TomCat.PrefabAsset" or
        "TomCat.SkeletonAsset" or
        "TomCat.SkeletalClipAsset" or "TomCat.AnimationMontageAsset";

    private static uint ReadLifecycle(INamedTypeSymbol script, SourceProductionContext context)
    {
        uint result = 0;
        (string Name, uint Flag, string? Arg)[] callbacks =
        [
            ("Awake", 1u << 0, null), ("OnEnable", 1u << 1, null), ("Update", 1u << 2, null),
            ("FixedUpdate", 1u << 3, null), ("OnCollisionEnter2D", 1u << 4, "TomCat.Collision2D"),
            ("OnCollisionExit2D", 1u << 5, "TomCat.Collision2D"), ("OnTriggerEnter2D", 1u << 6, "TomCat.Trigger2D"),
            ("OnTriggerExit2D", 1u << 7, "TomCat.Trigger2D"), ("OnDisable", 1u << 8, null), ("OnDestroy", 1u << 9, null),
            ("LateUpdate", 1u << 10, null), ("Start", 1u << 11, null),
            ("OnCollisionEnter", 1u << 12, "TomCat.Collision3D"), ("OnCollisionStay", 1u << 13, "TomCat.Collision3D"),
            ("OnCollisionExit", 1u << 14, "TomCat.Collision3D"), ("OnTriggerEnter", 1u << 15, "TomCat.Trigger3D"),
            ("OnTriggerStay", 1u << 16, "TomCat.Trigger3D"), ("OnTriggerExit", 1u << 17, "TomCat.Trigger3D"),
            ("OnDrawGizmos", 1u << 18, null)
        ];
        foreach ((string name, uint flag, string? argument) in callbacks)
        {
            for (INamedTypeSymbol? type = script; type is not null && type.ToDisplayString() != BehaviourMetadataName; type = type.BaseType)
            {
                int count = argument is null ? 0 : 1;
                var methods = type.GetMembers(name).OfType<IMethodSymbol>().ToArray();
                bool Valid(IMethodSymbol method) => !method.IsStatic && !method.IsAsync && method.ReturnsVoid && !method.IsGenericMethod && method.Parameters.Length == count && (count == 0 || (method.Parameters[0].RefKind == RefKind.None && method.Parameters[0].Type.ToDisplayString() == argument));
                foreach (var method in methods.Where(method => !Valid(method)))
                    context.ReportDiagnostic(Diagnostic.Create(Error("TCG011", "Invalid lifecycle message", "Lifecycle message '{0}' must be a synchronous non-static void method with {1}; use Tasks.Run for asynchronous work"), method.Locations.FirstOrDefault(), name, count == 0 ? "no parameters" : "one " + argument + " parameter"));
                if (methods.Any(Valid))
                {
                    result |= flag;
                    break;
                }
            }
        }
        return result;
    }

    private static int ReadExecutionOrder(INamedTypeSymbol script)
    {
        AttributeData? attribute = FindAttribute(script, "TomCat.DefaultExecutionOrderAttribute");
        return attribute is { ConstructorArguments.Length: 1 }
            ? (int)(attribute.ConstructorArguments[0].Value ?? 0)
            : 0;
    }

    private static (float? Minimum, float? Maximum) ReadRange(IFieldSymbol field)
    {
        AttributeData? attribute = FindAttribute(field, "TomCat.RangeAttribute");
        if (attribute is not { ConstructorArguments.Length: 2 })
            return (null, null);
        return (Convert.ToSingle(attribute.ConstructorArguments[0].Value),
            Convert.ToSingle(attribute.ConstructorArguments[1].Value));
    }

    private static string? ReadStringArgument(ISymbol symbol, string attributeName)
    {
        AttributeData? attribute = FindAttribute(symbol, attributeName);
        return attribute is { ConstructorArguments.Length: 1 }
            ? attribute.ConstructorArguments[0].Value as string
            : null;
    }

    private static List<string> ReadFormerNames(IFieldSymbol field) => field.GetAttributes()
        .Where(static attribute => attribute.AttributeClass?.ToDisplayString() ==
            "TomCat.FormerlySerializedAsAttribute")
        .Select(static attribute => attribute.ConstructorArguments[0].Value as string)
        .Where(static value => !string.IsNullOrWhiteSpace(value))
        .Cast<string>()
        .ToList();

    private static string CreateFieldId(ulong assetHandle, INamedTypeSymbol script, string fieldName)
    {
        string identity = $"{assetHandle}:{script.ToDisplayString(SymbolDisplayFormat.CSharpErrorMessageFormat)}:{fieldName}";
        byte[] hash = SHA256.HashData(Encoding.UTF8.GetBytes(identity));
        return Convert.ToHexString(hash, 0, 16).ToLowerInvariant();
    }

    private static bool DerivesFrom(INamedTypeSymbol type, INamedTypeSymbol expectedBase)
    {
        for (INamedTypeSymbol? current = type.BaseType; current is not null; current = current.BaseType)
        {
            if (SymbolEqualityComparer.Default.Equals(current, expectedBase))
                return true;
        }
        return false;
    }

    private static bool HasAttribute(ISymbol symbol, string metadataName) =>
        FindAttribute(symbol, metadataName) is not null;

    private static AttributeData? FindAttribute(ISymbol symbol, string metadataName) =>
        symbol.GetAttributes().FirstOrDefault(attribute =>
            attribute.AttributeClass?.ToDisplayString() == metadataName);

    private static void EmitManifest(SourceProductionContext context, List<ManifestScript> scripts,
        List<ManifestDataAsset>? dataAssets = null)
    {
        // This project references only Roslyn, so it cannot read
        // ManagedAbi.ScriptManifestVersion and has to hardcode the version.
        // ScriptHost/Manifest.cs compares the emitted value against that constant
        // and throws on mismatch, and Program.cs asserts the generator's output
        // equals ManagedAbi.ScriptManifestVersion, so a bump that misses this line
        // fails the Managed regression rather than shipping silently.
        string json = JsonSerializer.Serialize(
            new ManifestRoot { Version = 1, Scripts = scripts, ScriptableObjects = dataAssets },
            ManifestJsonContext.Default.ManifestRoot);
        string literal = SymbolDisplay.FormatLiteral(json, quote: true);
        string source = $$"""
            // <auto-generated />
            namespace TomCat.Generated;

            [global::System.Runtime.CompilerServices.CompilerGenerated]
            public static class ScriptManifest
            {
                public static string Json => {{literal}};
            }
            """;
        context.AddSource("TomCat.ScriptManifest.g.cs", SourceText.From(source, Encoding.UTF8));
    }

    private static string NormalizePath(string value) => value.Replace('\\', '/').TrimStart('/');

    private static DiagnosticDescriptor Error(string id, string title, string message) =>
        new(id, title, message, "TomCat.Scripting", DiagnosticSeverity.Error, isEnabledByDefault: true);

    private sealed class ManifestRoot
    {
        public uint Version { get; init; }
        public List<ManifestScript> Scripts { get; init; } = [];
        public List<ManifestDataAsset>? ScriptableObjects { get; init; }
    }

    private sealed class ManifestDataAsset
    {
        public string TypeName { get; init; } = string.Empty;
        public string? MenuName { get; init; }
        public string? FileName { get; init; }
        public int Order { get; init; }
        public List<ManifestField> Fields { get; init; } = [];
    }

    private sealed class ManifestScript
    {
        public ulong AssetHandle { get; init; }
        public string TypeName { get; init; } = string.Empty;
        public int ExecutionOrder { get; init; }
        public bool DisallowMultiple { get; init; }
        public uint Lifecycle { get; init; }
        public List<string> Methods { get; init; } = [];
        public List<ManifestField> Fields { get; init; } = [];
    }

    private sealed class ManifestField
    {
        public string Id { get; init; } = string.Empty;
        public string Name { get; init; } = string.Empty;
        public string Type { get; init; } = string.Empty;
        public string? TypeName { get; init; }
        public bool IsPublic { get; init; }
        public bool Hidden { get; init; }
        public string? Header { get; init; }
        public string? Tooltip { get; init; }
        public float? RangeMin { get; init; }
        public float? RangeMax { get; init; }
        public List<string>? ReferenceScripts { get; init; }
        public bool? ReferenceRequired { get; init; }
        public List<string> FormerNames { get; init; } = [];
    }

    [JsonSourceGenerationOptions(PropertyNamingPolicy = JsonKnownNamingPolicy.CamelCase,
        DefaultIgnoreCondition = JsonIgnoreCondition.WhenWritingNull)]
    [JsonSerializable(typeof(ManifestRoot))]
    private sealed partial class ManifestJsonContext : JsonSerializerContext;
}
