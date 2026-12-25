using System.Text.Json;
using System.Text.Json.Serialization;

namespace TomCat;

/// <summary>Unity-compatible 16-bit physics layer bitmask matching TomCat's 16 project layers.</summary>
public struct LayerMask : IEquatable<LayerMask>
{
    public int Value;
    [JsonIgnore] public int value { readonly get => Value; set => Value = value; }

    public LayerMask(int value) => Value = value;
    public LayerMask(uint value) => Value = unchecked((int)value);

    public static LayerMask Everything => new(0xFFFF);
    public static LayerMask Nothing => new(0);

    public static implicit operator int(LayerMask mask) => mask.Value;
    public static implicit operator uint(LayerMask mask) => unchecked((uint)mask.Value) & 0xFFFFu;
    public static implicit operator LayerMask(int value) => new(value);

    public readonly bool Contains(int layer) => layer >= 0 && layer < 16 && (Value & (1 << layer)) != 0;
    public readonly bool Contains(uint layer) => layer < 16 && (Value & (1 << (int)layer)) != 0;
    public readonly LayerMask WithLayer(int layer) => layer >= 0 && layer < 16 ? new(Value | (1 << layer)) : this;
    public readonly LayerMask WithoutLayer(int layer) => layer >= 0 && layer < 16 ? new(Value & ~(1 << layer)) : this;

    public readonly bool Equals(LayerMask other) => Value == other.Value;
    public override readonly bool Equals(object? obj) => obj is LayerMask other && Equals(other);
    public override readonly int GetHashCode() => Value.GetHashCode();
    public override readonly string ToString() => $"LayerMask(0x{unchecked((uint)Value) & 0xFFFFu:X4})";
}

/// <summary>Single keyframe in an <see cref="AnimationCurve"/> with cubic Hermite tangents.</summary>
[Serializable]
public struct Keyframe
{
    public float Time;
    public float Value;
    public float InTangent;
    public float OutTangent;

    [JsonIgnore] public float time { readonly get => Time; set => Time = value; }
    [JsonIgnore] public float value { readonly get => Value; set => Value = value; }
    [JsonIgnore] public float inTangent { readonly get => InTangent; set => InTangent = value; }
    [JsonIgnore] public float outTangent { readonly get => OutTangent; set => OutTangent = value; }

    public Keyframe(float time, float value, float inTangent = 0.0f, float outTangent = 0.0f) =>
        (Time, Value, InTangent, OutTangent) = (time, value, inTangent, outTangent);
}

/// <summary>Unity-compatible cubic Hermite animation curve for gameplay tuning and easing.</summary>
[Serializable]
public sealed class AnimationCurve
{
    public Keyframe[] Keys { get; set; } = [];

    [JsonIgnore] public int Length => Keys.Length;

    public AnimationCurve() { }

    public AnimationCurve(params Keyframe[] keys)
    {
        Keys = keys is null ? [] : (Keyframe[])keys.Clone();
        Array.Sort(Keys, static (a, b) => a.Time.CompareTo(b.Time));
    }

    public static AnimationCurve Linear(float timeStart, float valueStart, float timeEnd, float valueEnd)
    {
        float dt = timeEnd - timeStart;
        float slope = MathF.Abs(dt) > 1e-6f ? (valueEnd - valueStart) / dt : 0.0f;
        return new AnimationCurve(
            new Keyframe(timeStart, valueStart, slope, slope),
            new Keyframe(timeEnd, valueEnd, slope, slope));
    }

    public static AnimationCurve EaseInOut(float timeStart, float valueStart, float timeEnd, float valueEnd) =>
        new(new Keyframe(timeStart, valueStart, 0.0f, 0.0f),
            new Keyframe(timeEnd, valueEnd, 0.0f, 0.0f));

    public static AnimationCurve Constant(float timeStart, float timeEnd, float value) =>
        Linear(timeStart, value, timeEnd, value);

    public float Evaluate(float time)
    {
        if (Keys is null || Keys.Length == 0)
            return 0.0f;
        if (Keys.Length == 1 || time <= Keys[0].Time)
            return Keys[0].Value;
        if (time >= Keys[^1].Time)
            return Keys[^1].Value;

        for (int i = 0; i < Keys.Length - 1; ++i)
        {
            Keyframe a = Keys[i];
            Keyframe b = Keys[i + 1];
            if (time < a.Time || time > b.Time)
                continue;
            float dt = b.Time - a.Time;
            if (dt <= 1e-6f)
                return b.Value;
            float t = (time - a.Time) / dt;
            float t2 = t * t;
            float t3 = t2 * t;
            float h00 = 2.0f * t3 - 3.0f * t2 + 1.0f;
            float h10 = t3 - 2.0f * t2 + t;
            float h01 = -2.0f * t3 + 3.0f * t2;
            float h11 = t3 - t2;
            return h00 * a.Value + h10 * dt * a.OutTangent + h01 * b.Value + h11 * dt * b.InTangent;
        }
        return Keys[^1].Value;
    }
}

[Serializable]
public struct GradientColorKey
{
    public Color Color;
    public float Time;
    public GradientColorKey(Color color, float time) => (Color, Time) = (color, Math.Clamp(time, 0.0f, 1.0f));
}

[Serializable]
public struct GradientAlphaKey
{
    public float Alpha;
    public float Time;
    public GradientAlphaKey(float alpha, float time) => (Alpha, Time) = (Math.Clamp(alpha, 0.0f, 1.0f), Math.Clamp(time, 0.0f, 1.0f));
}

/// <summary>Unity-compatible multi-stop color and alpha gradient.</summary>
[Serializable]
public sealed class Gradient
{
    public GradientColorKey[] ColorKeys { get; set; } =
    [
        new(Color.White, 0.0f),
        new(Color.White, 1.0f)
    ];

    public GradientAlphaKey[] AlphaKeys { get; set; } =
    [
        new(1.0f, 0.0f),
        new(1.0f, 1.0f)
    ];

    public void SetKeys(GradientColorKey[] colorKeys, GradientAlphaKey[] alphaKeys)
    {
        ColorKeys = colorKeys is null ? [] : (GradientColorKey[])colorKeys.Clone();
        AlphaKeys = alphaKeys is null ? [] : (GradientAlphaKey[])alphaKeys.Clone();
        Array.Sort(ColorKeys, static (a, b) => a.Time.CompareTo(b.Time));
        Array.Sort(AlphaKeys, static (a, b) => a.Time.CompareTo(b.Time));
    }

    public Color Evaluate(float time)
    {
        float t = Math.Clamp(time, 0.0f, 1.0f);
        Color rgb = EvaluateColor(t);
        float alpha = EvaluateAlpha(t);
        return new(rgb.R, rgb.G, rgb.B, alpha);
    }

    private Color EvaluateColor(float t)
    {
        if (ColorKeys is null || ColorKeys.Length == 0) return Color.White;
        if (ColorKeys.Length == 1 || t <= ColorKeys[0].Time) return ColorKeys[0].Color;
        if (t >= ColorKeys[^1].Time) return ColorKeys[^1].Color;
        for (int i = 0; i < ColorKeys.Length - 1; ++i)
        {
            GradientColorKey a = ColorKeys[i], b = ColorKeys[i + 1];
            if (t >= a.Time && t <= b.Time)
            {
                float dt = b.Time - a.Time;
                float u = dt > 1e-6f ? (t - a.Time) / dt : 1.0f;
                return Color.Lerp(a.Color, b.Color, u);
            }
        }
        return ColorKeys[^1].Color;
    }

    private float EvaluateAlpha(float t)
    {
        if (AlphaKeys is null || AlphaKeys.Length == 0) return 1.0f;
        if (AlphaKeys.Length == 1 || t <= AlphaKeys[0].Time) return AlphaKeys[0].Alpha;
        if (t >= AlphaKeys[^1].Time) return AlphaKeys[^1].Alpha;
        for (int i = 0; i < AlphaKeys.Length - 1; ++i)
        {
            GradientAlphaKey a = AlphaKeys[i], b = AlphaKeys[i + 1];
            if (t >= a.Time && t <= b.Time)
            {
                float dt = b.Time - a.Time;
                float u = dt > 1e-6f ? (t - a.Time) / dt : 1.0f;
                return Mathf.Lerp(a.Alpha, b.Alpha, u);
            }
        }
        return AlphaKeys[^1].Alpha;
    }
}

/// <summary>Unity-style typed event supporting runtime listeners and clean gameplay decoupling.</summary>
public sealed class SerializableEvent<T>
{
    private event Action<T>? _listeners;
    private int _count;

    public int ListenerCount => _count;

    public void AddListener(Action<T> listener)
    {
        ArgumentNullException.ThrowIfNull(listener);
        _listeners += listener;
        ++_count;
    }

    public void RemoveListener(Action<T> listener)
    {
        ArgumentNullException.ThrowIfNull(listener);
        if (_listeners is null) return;
        _listeners -= listener;
        _count = _listeners?.GetInvocationList().Length ?? 0;
    }

    public void RemoveAllListeners()
    {
        _listeners = null;
        _count = 0;
    }

    public void Invoke(T arg) => _listeners?.Invoke(arg);
}

/// <summary>
/// Unity-style data asset base class for buffs, stats, wave tables, upgrade cards,
/// and shared runtime sets. Backed by JSON files (<c>.tcdata</c>) with caching and
/// deterministic cloning via <see cref="Instantiate{T}(T)"/>.
/// </summary>
public abstract class ScriptableObject
{
    private static readonly object s_cacheGate = new();
    private static JsonSerializerOptions? s_jsonOptions;
    private static readonly Dictionary<string, ScriptableObject> s_cache = new(StringComparer.OrdinalIgnoreCase);
    private static volatile bool s_playModeReadOnly;
    private static Func<ulong, byte[]?>? s_assetBytesProvider;

    /// <summary>True while a Play domain is active. Blocks writing source config assets via Save().</summary>
    public static bool IsPlayModeReadOnly => s_playModeReadOnly;

    internal static void SetPlayModeActive(bool active) => s_playModeReadOnly = active;

    /// <summary>Registers a cooked/runtime byte provider so LoadByHandle works in packed Players without disk paths.</summary>
    internal static void SetAssetBytesProvider(Func<ulong, byte[]?>? provider) => s_assetBytesProvider = provider;

    private static JsonSerializerOptions GetJsonOptions()
    {
        lock (s_cacheGate)
        {
            return s_jsonOptions ??= new JsonSerializerOptions
            {
                WriteIndented = true,
                IncludeFields = true,
                PropertyNameCaseInsensitive = true,
                Converters = { new JsonStringEnumConverter() }
            };
        }
    }

    public string Name { get; set; } = string.Empty;
    [JsonIgnore] public string name { get => Name; set => Name = value; }

    protected virtual void OnEnable() { }
    protected virtual void OnDisable() { }

    public static T CreateInstance<T>() where T : ScriptableObject, new()
    {
        T instance = new() { Name = typeof(T).Name };
        instance.OnEnable();
        return instance;
    }

    public static T Instantiate<T>(T source) where T : ScriptableObject
    {
        ArgumentNullException.ThrowIfNull(source);
        JsonSerializerOptions options = GetJsonOptions();
        string json = JsonSerializer.Serialize(source, typeof(T), options);
        T copy = (T)(JsonSerializer.Deserialize(json, typeof(T), options)
            ?? throw new InvalidDataException($"Could not clone ScriptableObject '{typeof(T).Name}'."));
        copy.OnEnable();
        return copy;
    }

    public static T Load<T>(string filePath, bool useCache = true) where T : ScriptableObject
    {
        ArgumentException.ThrowIfNullOrWhiteSpace(filePath);
        string key = $"{typeof(T).FullName}::{Path.GetFullPath(filePath)}";
        if (useCache)
        {
            lock (s_cacheGate)
            {
                if (s_cache.TryGetValue(key, out ScriptableObject? cached) && cached is T typed)
                    return typed;
            }
        }
        string json = File.ReadAllText(filePath);
        T asset = LoadFromJson<T>(json, Path.GetFileNameWithoutExtension(filePath));
        if (useCache)
        {
            lock (s_cacheGate)
                s_cache[key] = asset;
        }
        return asset;
    }

    /// <summary>Loads an isolated mutable copy so modifying instance A never mutates instance B or the shared cache.</summary>
    public static T LoadIsolated<T>(string filePath) where T : ScriptableObject
    {
        T cached = Load<T>(filePath, useCache: true);
        return Instantiate(cached);
    }

    /// <summary>Deserializes a ScriptableObject from raw JSON (used by both disk and cooked package byte paths).</summary>
    public static T LoadFromJson<T>(string json, string? fallbackName = null) where T : ScriptableObject
    {
        ArgumentException.ThrowIfNullOrWhiteSpace(json);
        T asset = (T)(JsonSerializer.Deserialize(json, typeof(T), GetJsonOptions())
            ?? throw new InvalidDataException($"Could not deserialize JSON as '{typeof(T).Name}'."));
        if (string.IsNullOrEmpty(asset.Name) && !string.IsNullOrEmpty(fallbackName))
            asset.Name = fallbackName;
        asset.OnEnable();
        return asset;
    }

    /// <summary>Loads a data asset by AssetHandle from the mounted cooked package or project asset manager (no source path needed).</summary>
    public static T LoadByHandle<T>(ulong assetHandle, bool isolatedCopy = true) where T : ScriptableObject
    {
        if (assetHandle == 0)
            throw new ArgumentException("AssetHandle must be nonzero.", nameof(assetHandle));
        string key = $"{typeof(T).FullName}::handle::{assetHandle}";
        T? cachedTyped = null;
        lock (s_cacheGate)
        {
            if (s_cache.TryGetValue(key, out ScriptableObject? cached) && cached is T typed)
                cachedTyped = typed;
        }
        if (cachedTyped is null)
        {
            Func<ulong, byte[]?>? provider = s_assetBytesProvider;
            byte[]? bytes = provider is not null
                ? provider(assetHandle)
                : NativeBridge.TryReadDataAssetBytes(assetHandle);
            if (bytes is null || bytes.Length == 0)
                throw new FileNotFoundException($"Data asset handle {assetHandle} could not be read from active package or project.");
            string json = System.Text.Encoding.UTF8.GetString(bytes);
            cachedTyped = LoadFromJson<T>(json, $"Asset_{assetHandle}");
            lock (s_cacheGate)
                s_cache[key] = cachedTyped;
        }
        return isolatedCopy ? Instantiate(cachedTyped) : cachedTyped;
    }

    public void Save(string filePath)
    {
        ArgumentException.ThrowIfNullOrWhiteSpace(filePath);
        if (s_playModeReadOnly)
            throw new InvalidOperationException(
                "ScriptableObject.Save is blocked during Play mode to protect authoring configuration assets. Use SaveData for runtime persistence.");
        string? directory = Path.GetDirectoryName(filePath);
        if (!string.IsNullOrEmpty(directory))
            Directory.CreateDirectory(directory);
        string json = JsonSerializer.Serialize(this, GetType(), GetJsonOptions());
        File.WriteAllText(filePath, json);
    }

    public static void ClearCache()
    {
        ScriptableObject[] items;
        lock (s_cacheGate)
        {
            items = [.. s_cache.Values];
            s_cache.Clear();
            s_jsonOptions = null;
        }
        foreach (ScriptableObject item in items)
        {
            try
            {
                item.OnDisable();
            }
            catch (Exception exception)
            {
                NativeBridge.ReportManagedException(
                    $"ScriptableObject.OnDisable failed during cache clear: {exception}");
            }
        }
    }
}
