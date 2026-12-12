using System.Text;
using TomCat.Interop;

namespace TomCat;

public sealed partial class VirtualCamera
{
    public void ResetDamping() => NativeBridge.Cinematic(Entity, 12);
}

public sealed partial class CameraBrain
{
    public ulong CurrentCameraId => NativeBridge.Cinematic(Entity, 10).Id;
    public float BlendWeight => (float)NativeBridge.Cinematic(Entity, 10).Value;
    /// <summary>Vertical FOV in radians, or orthographic half height.</summary>
    public float Lens => (float)NativeBridge.Cinematic(Entity, 11).Value;
}

public sealed partial class TimelineDirector
{
    public double Time => NativeBridge.Cinematic(Entity, 0).Value;
    public bool IsPlaying => NativeBridge.Cinematic(Entity, 0).Id == 1;
    public bool IsPaused => NativeBridge.Cinematic(Entity, 0).Id == 2;
    public void Play() => NativeBridge.Cinematic(Entity, 1);
    public void Pause() => NativeBridge.Cinematic(Entity, 2);
    public void Resume() => NativeBridge.Cinematic(Entity, 3);
    public void Stop() => NativeBridge.Cinematic(Entity, 4);
    public void Skip() => NativeBridge.Cinematic(Entity, 5);
    public void Seek(double seconds) => NativeBridge.Cinematic(Entity, 6, seconds);
    public void Bind(ulong slotId, Entity target) => NativeBridge.Cinematic(Entity, 7, 0, slotId, target);

    private sealed class Handlers
    {
        public Action<string>? Signal;
        public Action<bool>? Finished;
    }
    private static readonly Dictionary<Entity, Handlers> Listeners = [];
    private Handlers GetListeners()
    {
        if (!Listeners.TryGetValue(Entity, out var handlers)) Listeners.Add(Entity, handlers = new());
        return handlers;
    }
    private void Prune(Handlers handlers)
    {
        if (handlers.Signal == null && handlers.Finished == null) Listeners.Remove(Entity);
    }
    public event Action<string> Signal
    {
        add => GetListeners().Signal += value;
        remove { var h = GetListeners(); h.Signal -= value; Prune(h); }
    }
    /// <summary>Called once on completion. The argument is true for Skip.</summary>
    public event Action<bool> Finished
    {
        add => GetListeners().Finished += value;
        remove { var h = GetListeners(); h.Finished -= value; Prune(h); }
    }
    internal static void Clear(ulong session)
    {
        foreach (var entity in Listeners.Keys.Where(x => x.SceneSessionId == session).ToArray())
            Listeners.Remove(entity);
    }
    internal static void Dispatch(ulong session, CancellationToken token)
    {
        foreach (var (entity, handlers) in Listeners.ToArray())
        {
            if (entity.SceneSessionId != session) continue;
            using var scope = ScriptExecutionContext.Enter(entity, token);
            if (!entity.IsValid || !entity.HasComponent<TimelineDirector>()) { Listeners.Remove(entity); continue; }
            var batch = new List<(ulong Id, string Key)>();
            while (NativeBridge.ReadTimelineEvent(entity, out var item)) batch.Add(item);
            foreach (var (kind, key) in batch)
            {
                if (!entity.IsValid || !Listeners.ContainsKey(entity)) break;
                try
                {
                    if (kind == 1) handlers.Signal?.Invoke(key);
                    else handlers.Finished?.Invoke(kind == 3);
                }
                catch (Exception ex) { Log.Warn($"Timeline callback failed on {entity.Id}: {ex}"); }
            }
        }
    }
}

internal static unsafe partial class NativeBridge
{
    [System.Runtime.InteropServices.StructLayout(System.Runtime.InteropServices.LayoutKind.Sequential)]
    internal struct CinematicsApi
    {
        public uint Version, Size;
        public delegate* unmanaged[Cdecl]<NativeEntityHandleV1, int, ulong, NativeEntityHandleV1, double*, ulong*, byte*, uint, uint*, int> Command;
    }
    private static CinematicsApi s_cinema;

    internal static (double Value, ulong Id) Cinematic(Entity entity, int op, double value = 0,
        ulong slot = 0, Entity? target = null)
    {
        Require(s_cinema.Command != null, "Cinematics");
        ulong id = 0;
        uint length = 0;
        Check(s_cinema.Command(ToNative(entity), op, slot, target == null ? default : ToNative(target),
            &value, &id, null, 0, &length), $"Cinematics command {op}, entity {entity.Id}, slot {slot}");
        return (value, id);
    }

    internal static bool ReadTimelineEvent(Entity entity, out (ulong Id, string Key) item)
    {
        item = default;
        if (s_cinema.Command == null) return false;
        double value = 0;
        ulong id = 0;
        uint length = 0;
        byte* buffer = stackalloc byte[256];
        int status = s_cinema.Command(ToNative(entity), 8, 0, default, &value, &id, buffer, 256, &length);
        if (length > 256)
        {
            byte[] large = new byte[length];
            fixed (byte* ptr = large)
                status = s_cinema.Command(ToNative(entity), 8, 0, default, &value, &id, ptr, length, &length);
            if (status != 0) return false;
            item = (id, Encoding.UTF8.GetString(large));
        }
        else if (status == 0 && id != 0) item = (id, Encoding.UTF8.GetString(buffer, (int)length));
        else return false;
        return true;
    }
}
