namespace TomCat;

/// <summary>
/// Persistent, editor-wirable callback list — the serializable replacement for
/// delegate fields (TCG012). Declare it as a public field on a script:
/// <c>public SerializableEvent OnDie = new();</c>. Designers add listeners
/// (target entity + public parameterless void method) in the Inspector, and
/// gameplay code triggers them with <see cref="Invoke"/>.
/// </summary>
/// <remarks>
/// Listeners can be authored in the Inspector (persisted with the scene, exactly
/// like UIButton.OnClick) and/or added dynamically at runtime via
/// <see cref="AddListener"/> / <see cref="RemoveListener"/>. Stale persistent
/// targets are skipped with a warning instead of throwing.
/// </remarks>
public sealed class SerializableEvent
{
    private System.Action? _invoke;
    private System.Action? _runtimeListeners;
    private int _listenerCount;

    /// <summary>Number of persistent + runtime listeners currently registered.</summary>
    public int ListenerCount => _listenerCount + (_runtimeListeners?.GetInvocationList().Length ?? 0);

    public void AddListener(System.Action listener)
    {
        ArgumentNullException.ThrowIfNull(listener);
        _runtimeListeners += listener;
    }

    public void RemoveListener(System.Action listener)
    {
        ArgumentNullException.ThrowIfNull(listener);
        _runtimeListeners -= listener;
    }

    public void RemoveAllListeners() => _runtimeListeners = null;

    /// <summary>
    /// Invokes every enabled persistent listener in authoring order, followed by runtime listeners.
    /// </summary>
    public void Invoke()
    {
        _invoke?.Invoke();
        _runtimeListeners?.Invoke();
    }

    internal void Bind(System.Action invoke, int listenerCount)
    {
        _invoke = invoke;
        _listenerCount = listenerCount;
    }
}
