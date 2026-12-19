using System.Text;
using TomCat.Interop;

namespace TomCat;

public enum MontageEventKind { End = 1, Point, Begin, Ended }
public enum MontageExit { None, Completed, Interrupted, Stopped, Invalidated, Jumped }

public readonly record struct MontageEvent(ulong Instance, ulong SectionId, ulong Iteration,
    ulong NotifyId, long LocalTick, MontageEventKind Kind, MontageExit Reason, string Key);

public readonly struct MontageHandle
{
    private readonly Entity? owner;
    public ulong Id { get; }
    internal MontageHandle(Entity entity, ulong id) { owner = entity; Id = id; }

    private bool Command(int op, out MontageEvent result, double number = 0,
        string first = "", string second = "", string window = "")
    {
        result = default;
        return Id != 0 && owner is { IsValid: true } &&
            NativeBridge.Montage(owner, op, Id, out result, number, 0, first, second, window);
    }

    public bool IsPlaying => Command(4, out _);
    public string CurrentSection => Command(4, out var state) ? state.Key : string.Empty;
    public double Position => Command(4, out var state) ? state.LocalTick / 60000.0 : 0;
    public bool Stop(float blendOutSeconds = -1) => Command(1, out _, blendOutSeconds);
    public bool SetNextSection(string from, string to) => Command(2, out _, first: from, second: to);
    public bool TryQueueNext(string from, string to, string window) =>
        !string.IsNullOrWhiteSpace(window) && Command(2, out _, first: from, second: to, window: window);
    public bool JumpToSection(string name) => Command(3, out _, first: name);
}

public sealed partial class Animator
{
    public bool TryPlayMontage(AssetRef<AnimationMontageAsset> asset, out MontageHandle handle,
        string start = "", int priority = 0, double rate = 1)
    {
        handle = default;
        if (BindingKind != AnimatorTargetKind.Skeletal || asset.Handle == 0 ||
            !NativeBridge.Montage(Entity, 0, asset.Handle, out var result, rate, priority, start))
            return false;
        handle = new MontageHandle(Entity, result.Instance);
        return true;
    }

    public IDisposable SubscribeMontage(Action<MontageEvent> callback) =>
        MontageEvents.Subscribe(Entity, callback);
}

internal static class MontageEvents
{
    private static readonly Dictionary<Entity, Action<MontageEvent>> Listeners = new();

    private sealed class Subscription(Entity entity, Action<MontageEvent> callback) : IDisposable
    {
        private bool disposed;
        public void Dispose()
        {
            if (disposed) return;
            disposed = true;
            if (!Listeners.TryGetValue(entity, out var handlers)) return;
            if (handlers - callback is { } rest) Listeners[entity] = rest;
            else
            {
                Listeners.Remove(entity);
                if (entity.IsValid) NativeBridge.Montage(entity, 5, 0, out _);
            }
        }
    }

    internal static IDisposable Subscribe(Entity entity, Action<MontageEvent> callback)
    {
        ArgumentNullException.ThrowIfNull(callback);
        if (!NativeBridge.Montage(entity, 5, 0, out _, priority: 1))
            throw new InvalidOperationException("Montage event subscription failed.");
        Listeners.TryGetValue(entity, out var handlers);
        Listeners[entity] = handlers + callback;
        return new Subscription(entity, callback);
    }

    internal static void Clear(ulong session)
    {
        foreach (var e in Listeners.Keys.Where(e => e.SceneSessionId == session).ToArray())
            Listeners.Remove(e);
    }

    internal static void Dispatch(ulong session, CancellationToken token)
    {
        if (Listeners.Count == 0) return;
        // Drain before invoking callbacks. Replay from a callback belongs to the next batch.
        var batch = new List<(Entity, MontageEvent)>();
        foreach (var e in Listeners.Keys.ToArray())
        {
            if (e.SceneSessionId != session) continue;
            using var scope = ScriptExecutionContext.Enter(e, token);
            if (!e.IsValid || !e.HasComponent<Animator>()) { Listeners.Remove(e); continue; }
            while (NativeBridge.Montage(e, 6, 0, out var item)) batch.Add((e, item));
        }
        foreach (var (entity, item) in batch)
        {
            using var scope = ScriptExecutionContext.Enter(entity, token);
            if (!entity.IsValid || !Listeners.TryGetValue(entity, out var handlers)) continue;
            foreach (Action<MontageEvent> handler in handlers.GetInvocationList())
            {
                try { handler(item); }
                catch (Exception ex) { Log.Warn($"Montage callback failed on {entity.Id}: {ex}"); }
            }
        }
    }
}

internal static unsafe partial class NativeBridge
{
    [System.Runtime.InteropServices.StructLayout(System.Runtime.InteropServices.LayoutKind.Sequential)]
    internal struct MontageApi
    {
        public uint Version, Size;
        public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, int, ulong, int, double,
            NativeUtf8View, NativeUtf8View, NativeUtf8View, ulong*, byte*, int> Command;
    }
    private static MontageApi s_montage;

    internal static bool Montage(Entity entity, int op, ulong id, out MontageEvent result,
        double value = 0, int priority = 0, string first = "", string second = "", string window = "")
    {
        Require(s_montage.Command != null, "MontageApiV1");
        result = default;
        byte* key = stackalloc byte[129];
        key[0] = 0;
        ulong* data = stackalloc ulong[7];
        new Span<ulong>(data, 7).Clear();
        var a = Encoding.UTF8.GetBytes(first);
        var b = Encoding.UTF8.GetBytes(second);
        var c = Encoding.UTF8.GetBytes(window);
        fixed (byte* x = a, y = b, z = c)
        {
            if (s_montage.Command(ToNative(entity), op, id, priority, value,
                new NativeUtf8View(x, (ulong)a.Length), new NativeUtf8View(y, (ulong)b.Length),
                new NativeUtf8View(z, (ulong)c.Length), data, key) != 0) return false;
        }
        int length = 0;
        while (length < 128 && key[length] != 0) ++length;
        result = new MontageEvent(data[0], data[1], data[2], data[3], (long)data[4],
            (MontageEventKind)data[5], (MontageExit)data[6], Encoding.UTF8.GetString(key, length));
        return true;
    }
}
