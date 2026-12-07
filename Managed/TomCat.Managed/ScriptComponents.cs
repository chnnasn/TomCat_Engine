namespace TomCat;

/// <summary>A live script attachment visible to component lookups.</summary>
internal readonly record struct ScriptBehaviour(Entity Entity, MonoBehaviour Behaviour);

/// <summary>
/// Seam between the component APIs and the script host. The host installs one
/// enumerator that lists every live attachment of a scene session; the
/// managed API then resolves script classes in <see cref="Entity.GetComponent{T}"/>,
/// <see cref="World.Find{T}"/> and friends on top of it. Installed exactly once
/// when the first scene runtime is created.
/// </summary>
internal static class ScriptComponents
{
    private static Func<ulong, IEnumerable<ScriptBehaviour>>? s_enumerateSession;

    internal static void Install(Func<ulong, IEnumerable<ScriptBehaviour>> enumerateSession)
    {
        if (enumerateSession is null)
            throw new ArgumentNullException(nameof(enumerateSession));
        Interlocked.Exchange(ref s_enumerateSession, enumerateSession);
    }

    internal static IEnumerable<ScriptBehaviour> EnumerateSession(ulong sceneSessionId)
    {
        Func<ulong, IEnumerable<ScriptBehaviour>>? enumerate =
            Volatile.Read(ref s_enumerateSession);
        return enumerate?.Invoke(sceneSessionId) ?? [];
    }

    /// <summary>
    /// The first live behaviour of <paramref name="type"/> (subclasses match)
    /// attached to <paramref name="entity"/>, in attachment order, or null.
    /// </summary>
    internal static MonoBehaviour? FindOnEntity(Entity entity, Type type)
    {
        foreach (ScriptBehaviour candidate in EnumerateSession(entity.SceneSessionId))
            if (candidate.Entity.Equals(entity) && type.IsInstanceOfType(candidate.Behaviour))
                return candidate.Behaviour;
        return null;
    }

    /// <summary>Every live behaviour of <paramref name="type"/> (class or interface) on <paramref name="entity"/>.</summary>
    internal static List<MonoBehaviour> FindAllOnEntity(Entity entity, Type type)
    {
        var result = new List<MonoBehaviour>();
        foreach (ScriptBehaviour candidate in EnumerateSession(entity.SceneSessionId))
            if (candidate.Entity.Equals(entity) && type.IsInstanceOfType(candidate.Behaviour))
                result.Add(candidate.Behaviour);
        return result;
    }

    /// <summary>Every live behaviour of <paramref name="type"/> in the scene
    /// session, in attachment order.</summary>
    internal static IEnumerable<MonoBehaviour> EnumerateOfType(ulong sceneSessionId,
        Type type)
    {
        foreach (ScriptBehaviour candidate in EnumerateSession(sceneSessionId))
            if (type.IsInstanceOfType(candidate.Behaviour))
                yield return candidate.Behaviour;
    }
}
