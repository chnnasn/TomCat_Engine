namespace TomCat;

/// <summary>
/// Persistent, editor-wirable callback list — the serializable replacement for
/// delegate fields (TCG012). Declare it as a public field on a script:
/// <c>public SerializableEvent OnDie = new();</c>. Designers add listeners
/// (target entity + public parameterless void method) in the Inspector, and
/// gameplay code triggers them with <see cref="Invoke"/>.
/// </summary>
/// <remarks>
/// Listeners are authoring data persisted with the scene, exactly like
/// UIButton.OnClick. They bind at Play start from the scene payload; a
/// listener whose target no longer exists is skipped with a warning instead
/// of throwing. Runtime-added listeners are intentionally not part of this
/// type: use a plain C# <c>event</c> for code-side subscriptions.
/// </remarks>
public sealed class SerializableEvent
{
    private System.Action? _invoke;
    private int _listenerCount;

    /// <summary>Number of persistent listeners assigned in the editor.</summary>
    public int ListenerCount => _listenerCount;

    /// <summary>
    /// Invokes every enabled persistent listener in authoring order. Safe to
    /// call before Play: an unbound event is a no-op, mirroring an unassigned
    /// UnityEvent slot.
    /// </summary>
    public void Invoke()
    {
        _invoke?.Invoke();
    }

    internal void Bind(System.Action invoke, int listenerCount)
    {
        _invoke = invoke;
        _listenerCount = listenerCount;
    }
}
