namespace TomCat;

/// <summary>A scene object owned by the current runtime.</summary>
public sealed class GameObject : IEquatable<GameObject>
{
    internal GameObject(Entity entity) => Entity = entity;
    internal Entity Entity { get; }
    public string name { get => Entity.Name; set => Entity.Name = value; }
    public string tag { get => Entity.Tag; set => Entity.Tag = value; }
    public int layer { get => checked((int)Entity.Layer); set => Entity.Layer = checked((uint)value); }
    public bool activeSelf => Entity.ActiveSelf;
    public bool activeInHierarchy => Entity.ActiveInHierarchy;
    public Transform transform => Entity.GetComponent<Transform>();
    public void SetActive(bool value) => Entity.ActiveSelf = value;
    public bool CompareTag(string value) => tag == value;
    public T GetComponent<T>() where T : class => Entity.GetComponent<T>();
    public bool TryGetComponent<T>(out T component) where T : class => Entity.TryGetComponent(out component);
    public T[] GetComponents<T>() where T : class => Entity.GetComponents<T>();
    public T? GetComponentInChildren<T>(bool includeInactive = false) where T : class => Entity.GetComponentInChildren<T>(includeInactive);
    public T[] GetComponentsInChildren<T>(bool includeInactive = false) where T : class => Entity.GetComponentsInChildren<T>(includeInactive);
    public T? GetComponentInParent<T>(bool includeInactive = false) where T : class => Entity.GetComponentInParent<T>(includeInactive);
    public T[] GetComponentsInParent<T>(bool includeInactive = false) where T : class => Entity.GetComponentsInParent<T>(includeInactive);
    public T AddComponent<T>() where T : class, IEntityComponent => Entity.AddComponent<T>();
    public bool Equals(GameObject? other) => other is not null && Entity == other.Entity;
    public override bool Equals(object? other) => other is GameObject value && Equals(value);
    public override int GetHashCode() => Entity.GetHashCode();
    public static bool operator ==(GameObject? left, GameObject? right) => ReferenceEquals(left, right) || (left?.Equals(right) ?? false);
    public static bool operator !=(GameObject? left, GameObject? right) => !(left == right);
}

public static class Debug
{
    public static void Log(object? message) => TomCat.Log.Info(message?.ToString() ?? "null");
    public static void LogWarning(object? message) => TomCat.Log.Warn(message?.ToString() ?? "null");
    public static void LogError(object? message) => TomCat.Log.Error(message?.ToString() ?? "null");

    public static void DrawLine(Vector3 start, Vector3 end, Color? color = null, float duration = 0.0f)
    {
        if (!ScriptExecutionContext.IsActive) return;
        NativeBridge.DebugDrawLine(ScriptExecutionContext.CurrentEntity, start, end,
            color ?? Color.White, duration);
    }

    public static void DrawRay(Vector3 start, Vector3 direction, Color? color = null, float duration = 0.0f) =>
        DrawLine(start, start + direction, color, duration);
}

public static class Gizmos
{
    public static Color color { get; set; } = Color.White;

    public static void DrawLine(Vector3 from, Vector3 to) =>
        Debug.DrawLine(from, to, color, 0.0f);

    public static void DrawRay(Vector3 from, Vector3 direction) =>
        Debug.DrawLine(from, from + direction, color, 0.0f);

    public static void DrawWireCube(Vector3 center, Vector3 size)
    {
        Vector3 h = size * 0.5f;
        Vector3 p000 = center + new Vector3(-h.X, -h.Y, -h.Z);
        Vector3 p100 = center + new Vector3( h.X, -h.Y, -h.Z);
        Vector3 p110 = center + new Vector3( h.X,  h.Y, -h.Z);
        Vector3 p010 = center + new Vector3(-h.X,  h.Y, -h.Z);
        Vector3 p001 = center + new Vector3(-h.X, -h.Y,  h.Z);
        Vector3 p101 = center + new Vector3( h.X, -h.Y,  h.Z);
        Vector3 p111 = center + new Vector3( h.X,  h.Y,  h.Z);
        Vector3 p011 = center + new Vector3(-h.X,  h.Y,  h.Z);
        DrawLine(p000, p100); DrawLine(p100, p110); DrawLine(p110, p010); DrawLine(p010, p000);
        DrawLine(p001, p101); DrawLine(p101, p111); DrawLine(p111, p011); DrawLine(p011, p001);
        DrawLine(p000, p001); DrawLine(p100, p101); DrawLine(p110, p111); DrawLine(p010, p011);
    }

    public static void DrawWireSphere(Vector3 center, float radius, int segments = 24)
    {
        if (radius <= 0.0f || segments < 6) return;
        float step = Mathf.PI * 2.0f / segments;
        for (int i = 0; i < segments; ++i)
        {
            float a0 = i * step, a1 = (i + 1) * step;
            float c0 = MathF.Cos(a0) * radius, s0 = MathF.Sin(a0) * radius;
            float c1 = MathF.Cos(a1) * radius, s1 = MathF.Sin(a1) * radius;
            DrawLine(center + new Vector3(c0, s0, 0), center + new Vector3(c1, s1, 0));
            DrawLine(center + new Vector3(c0, 0, s0), center + new Vector3(c1, 0, s1));
            DrawLine(center + new Vector3(0, c0, s0), center + new Vector3(0, c1, s1));
        }
    }
}
