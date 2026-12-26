using System.Runtime.InteropServices;
using System.Text;
using System.Text.Json;
using TomCat.Interop;

namespace TomCat;

internal static unsafe partial class NativeBridge
{
    [StructLayout(LayoutKind.Sequential)]
    internal struct VfxApi
    {
        public uint Version, Size;
        public delegate* unmanaged[Cdecl]<NativeEntityHandleV1,ulong,NativeVector3,ulong,int> Spawn;
    }
    private static VfxApi s_vfx;
    internal static bool SpawnParticles(Entity owner,ulong graph,Vector3 position,ulong seed)
    {
        EnsureMainThread();
        return s_vfx.Spawn!=null && s_vfx.Spawn(ToNative(owner),graph,ToNative(position),seed)==0;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct GameplayAssetsApi
    {
        public uint Version, Size;
        public delegate* unmanaged[Cdecl]<ulong,uint,byte*,uint,uint*,int> Read;
        public delegate* unmanaged[Cdecl]<NativeEntityHandleV1,ulong,NativeUtf8View,NativeVector3,ulong,ulong*,int> Sound;
    }
    private static GameplayAssetsApi s_gameplay;
    internal static T ReadGameplay<T>(ulong handle, uint type)
    {
        EnsureMainThread();
        if (s_gameplay.Read == null) throw new NotSupportedException("GameplayAssetsV1 is unavailable.");
        uint count = 0;
        Check(s_gameplay.Read(handle,type,null,0,&count),"GameplayAsset.Size");
        var bytes = new byte[count];
        fixed (byte* p = bytes)
            Check(s_gameplay.Read(handle,type,p,(uint)bytes.Length,&count),"GameplayAsset.Read");
        return JsonSerializer.Deserialize<T>(bytes.AsSpan(0, (int)count))
            ?? throw new InvalidDataException("Missing gameplay asset");
    }
    internal static bool PostSound(Entity owner, ulong graph, string name, Vector3 at, ulong seed, out ulong voice)
    {
        EnsureMainThread();
        voice = 0;
        if (s_gameplay.Sound == null) return false;
        byte[] key = Encoding.UTF8.GetBytes(name);
        fixed (byte* data = key)
        fixed (ulong* output = &voice)
            return s_gameplay.Sound(ToNative(owner), graph, new(data,(ulong)key.Length), ToNative(at),seed,output)==0;
    }
}

public readonly record struct GameplayEvent(ulong Step, ulong Source, ulong Generation, ulong Sequence,
    string Key, Vector3 Position, float Radius)
{
    public ulong Seed => unchecked((Source ^ (Generation * 0x9e3779b97f4a7c15UL) ^ Step) * 1099511628211UL + Sequence);
}

/// <summary>Bounded event history. Each producer increments its own sequence within a lifetime.</summary>
public sealed class GameplayEvents
{
    private readonly Queue<GameplayEvent> history = new();
    private readonly Dictionary<(ulong,ulong),ulong> last = new();
    public ulong Dropped { get; private set; }
    public IReadOnlyCollection<GameplayEvent> History => history;
    public bool Publish(GameplayEvent e)
    {
        var source = (e.Source,e.Generation);
        if (e.Sequence == 0 || last.GetValueOrDefault(source) >= e.Sequence) return false;
        last[source] = e.Sequence;
        if (history.Count == 256) { history.Dequeue(); Dropped++; }
        history.Enqueue(e);
        return true;
    }
    public void Retire(ulong source, ulong generation) => last.Remove((source,generation));
}

public sealed class SoundBank
{
    public sealed record Entry(string Key, ulong GraphAssetHandle);
    public sealed record Definition(int Version, Entry[] Events);
    private readonly Dictionary<string,ulong> graphs = new(StringComparer.Ordinal);
    private readonly Entity owner;
    public SoundBank(Entity owner, ulong bank)
    {
        this.owner = owner;
        var def = NativeBridge.ReadGameplay<Definition>(bank,25);
        if (def.Version != 1 || def.Events == null) throw new InvalidDataException("Invalid sound bank.");
        foreach (var item in def.Events)
        {
            if (string.IsNullOrWhiteSpace(item.Key) || item.GraphAssetHandle==0 ||
                !graphs.TryAdd(item.Key,item.GraphAssetHandle)) throw new InvalidDataException("Invalid sound event.");
            NativeBridge.PostSound(owner,item.GraphAssetHandle,"",default,0,out _);
        }
    }
    public ulong Play(GameplayEvent e) => graphs.TryGetValue(e.Key,out var graph) &&
        NativeBridge.PostSound(owner,graph,e.Key,e.Position,e.Seed,out var voice) ? voice : 0;
}
