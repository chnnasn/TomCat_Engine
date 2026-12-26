using System.Runtime.InteropServices;
using TomCat.Interop;

namespace TomCat;

[StructLayout(LayoutKind.Sequential)]
public struct PlayerActionSample
{
    public ulong Action, Binding, Sequence;
    public double SourceTime;
    public float X, Y, Progress;
    public uint Flags;
}

internal static unsafe partial class NativeBridge
{
    [StructLayout(LayoutKind.Sequential)]
    internal struct ActionRequest
    {
        internal NativeEntityHandleV1 Owner;
        internal ulong Instance, Asset, Map, Action, Sequence;
        internal double Time;
        internal PlayerActionSample* Samples;
        internal uint Slot, Operation, Capacity, Count;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct PlayerActionsApi
    {
        public uint Version, Size;
        public delegate* unmanaged[Cdecl]<ActionRequest*, int> Call;
    }
    private static PlayerActionsApi s_actions;
    internal static bool PlayerAction(ref ActionRequest request, bool check = true)
    {
        EnsureMainThread();
        if (s_actions.Call == null) throw new NotSupportedException("PlayerActionsV1 is unavailable.");
        fixed (ActionRequest* p = &request)
        {
            int status = s_actions.Call(p);
            if (check) Check(status, "PlayerActions");
            return status == 0;
        }
    }
}

/// <summary>One native action instance per player. Call Update once before display-frame gameplay.</summary>
public class PlayerActions : IDisposable, IGamepadPlayer
{
    private NativeBridge.ActionRequest request;
    private readonly PlayerActionSample[] samples;
    private ulong frame = ulong.MaxValue;
    private readonly ulong defaultMap;
    private readonly List<Context> contexts = new();
    public ulong ActiveMap => request.Map;
    public ReadOnlySpan<PlayerActionSample> Samples => samples.AsSpan(0, (int)request.Count);

    public PlayerActions(Entity owner, ulong asset = 0, uint slot = 0)
    {
        request.Owner = NativeBridge.ToNative(owner);
        request.Asset = asset;
        request.Slot = slot;
        NativeBridge.PlayerAction(ref request);
        PlayerSlot=request.Slot;
        defaultMap = request.Map;
        samples = new PlayerActionSample[request.Capacity];
    }

    public unsafe void Update()
    {
        ObjectDisposedException.ThrowIf(request.Instance == 0, this);
        if (frame == Time.FrameCount) return;
        request.Time = Time.unscaledTimeAsDouble;
        request.Operation = 1;
        fixed (PlayerActionSample* p = samples)
        {
            request.Samples = p;
            try { NativeBridge.PlayerAction(ref request); }
            finally { request.Samples = null; }
        }
        frame = Time.FrameCount;
    }

    public uint PlayerSlot { get; private set; }
    public int PairedGamepad
    {
        get
        {
            var query=request;
            query.Operation=9;
            NativeBridge.PlayerAction(ref query);
            return query.Slot<16 ? (int)query.Slot : -1;
        }
    }
    public bool PairGamepad(uint device) => ChangeDevice(7,device);
    public void UnpairGamepad() => ChangeDevice(8,0);
    public bool TryJoinGamepad(uint button=7) => ChangeDevice(10,button);
    private bool ChangeDevice(uint operation,uint value)
    {
        ObjectDisposedException.ThrowIf(request.Instance==0,this);
        var change=request;
        change.Operation=operation;
        change.Slot=value;
        change.Action=value;
        if (!NativeBridge.PlayerAction(ref change,false)) return false;
        request.Count=0;
        return true;
    }
    public ActionValue Get(ulong id) => new(this, id);
    public bool RebindKey(ulong bindingId, KeyCode key)
    {
        request.Action = bindingId;
        request.Slot = (uint)key;
        request.Operation = 4;
        if (!NativeBridge.PlayerAction(ref request, false)) return false;
        request.Count = 0;
        return true;
    }

    public IDisposable PushContext(ulong map)
    {
        var token = new Context(this, map);
        contexts.Add(token);
        SelectContext();
        return token;
    }

    private sealed class Context(PlayerActions owner, ulong map) : IDisposable
    {
        internal readonly ulong Map = map;
        public void Dispose()
        {
            if (owner.contexts.Remove(this)) owner.SelectContext();
        }
    }

    private void SelectContext()
    {
        ulong map = contexts.Count == 0 ? defaultMap : contexts[^1].Map;
        if (request.Map == map) return;
        request.Map = map;
        request.Count = 0;
        request.Operation = 6;
        NativeBridge.PlayerAction(ref request);
    }

    public void Dispose()
    {
        if (request.Instance == 0) return;
        contexts.Clear();
        request.Operation = 5;
        NativeBridge.PlayerAction(ref request, false);
        request = default;
        GC.SuppressFinalize(this);
    }

    public readonly struct ActionValue(PlayerActions owner, ulong id)
    {
        public PlayerActionSample Sample
        {
            get
            {
                foreach (ref readonly var s in owner.Samples)
                    if (s.Action == id) return s;
                return default;
            }
        }
        public Vector2 ReadValue() { var s = Sample; return new(s.X, s.Y); }
        public float ReadAxis() => Sample.X;
        public bool WasPressedThisFrame() => (Sample.Flags & 2) != 0;
        public bool IsPressed() => (Sample.Flags & 1) != 0;
        public bool TryPeekBuffered(double window, out PlayerActionSample sample)
        {
            sample = Sample;
            return sample.Sequence != 0 && owner.request.Time - sample.SourceTime <= window;
        }
        public bool Confirm(ulong sequence) => Consume(sequence, 2);
        public void Clear() => Consume(0, 3);
        private bool Consume(ulong sequence, uint op)
        {
            owner.request.Operation = op;
            owner.request.Action = id;
            owner.request.Sequence = sequence;
            if (!NativeBridge.PlayerAction(ref owner.request, false)) return false;
            for (int i = 0; i < owner.request.Count; i++)
                if (owner.samples[i].Action == id) owner.samples[i].Sequence = 0;
            return true;
        }
    }
}
