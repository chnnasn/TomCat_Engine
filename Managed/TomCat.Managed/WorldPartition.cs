namespace TomCat;

/// <summary>A cell is identified by authored coordinates, never by a runtime entity id.</summary>
public readonly record struct WorldCell(int X, int Z);
public readonly record struct WorldTile(WorldCell Cell, SceneAsset Scene);
public enum WorldVisualState { Waiting, Ready, Headless }
public readonly record struct WorldCellReadiness(bool StateRestored, bool CollisionReady,
    bool SafeLanding, WorldVisualState Visual)
{
    public bool Traversable => StateRestored && CollisionReady && SafeLanding
        && Visual is WorldVisualState.Ready or WorldVisualState.Headless;
}
public readonly record struct WorldCellSnapshot(WorldCell Cell, ulong Generation, bool Active,
    WorldCellReadiness Readiness)
{
    public bool Traversable => Active && Readiness.Traversable;
}

/// <summary>Controls additive scenes from a permanent entry scene. Call Tick once per Update.</summary>
public sealed class WorldPartition : IRegionStreaming
{
    private readonly Dictionary<WorldCell, SceneAsset> tiles = new();
    private readonly Dictionary<SceneAsset, WorldCell> byScene = new();
    private readonly Dictionary<SceneAsset, double> outside = new();
    private readonly HashSet<SceneAsset> loaded = new();
    private ulong[] sceneHandles = new ulong[16];
    private readonly HashSet<SceneAsset> owned = new();
    private readonly Dictionary<WorldCell, WorldCellSnapshot> snapshots = new();
    private readonly Dictionary<WorldCell,double> demand = new();
    /// <summary>Renew once per update while an agent needs a cell. A canceled route expires automatically.</summary>
    public bool RequestCell(WorldCell cell)
    {
        if (!tiles.ContainsKey(cell)) return false;
        demand[cell] = time + 1;
        return true;
    }
    private ulong generation;
    private readonly string slot;
    private SaveDocument? state;
    private bool dirty;
    private double time, retryAt;
    private SceneAsset? pending, unloading;
    private readonly float size;
    public int ActiveRadius { get; }
    public int RetainRadius { get; }
    public float GraceSeconds { get; }
    public WorldCell Focus { get; private set; }
    public Vector3 OriginOffset { get; set; }
    public string? Error { get; private set; }
    public bool Ready { get; private set; }
    public int ResidentCount => loaded.Count;
    public event Action<WorldCell>? Activated;

    public WorldPartition(string saveSlot, IEnumerable<WorldTile> manifest, float cellSize = 256,
        int activeRadius = 1, int retainRadius = 2, float graceSeconds = 5)
    {
        ArgumentException.ThrowIfNullOrWhiteSpace(saveSlot);
        if (!float.IsFinite(cellSize) || cellSize <= 0 || activeRadius < 0 || retainRadius < activeRadius
            || !float.IsFinite(graceSeconds) || graceSeconds < 0) throw new ArgumentException("Invalid grid parameters");
        slot = saveSlot;
        size = cellSize;
        ActiveRadius = activeRadius;
        RetainRadius = retainRadius;
        GraceSeconds = graceSeconds;
        foreach (var tile in manifest)
            if (tile.Scene.Handle == 0 || !tiles.TryAdd(tile.Cell, tile.Scene) || !byScene.TryAdd(tile.Scene, tile.Cell))
                throw new ArgumentException($"Invalid or duplicate world tile {tile.Cell}");
        if (tiles.Count == 0) throw new ArgumentException("Empty world manifest");
    }

    public WorldCell CellAt(Vector3 point) => new(
        checked((int)Math.Floor((point.X + (double)OriginOffset.X) / (double)size)),
        checked((int)Math.Floor((point.Z + (double)OriginOffset.Z) / (double)size)));

    public bool IsLoaded(WorldCell cell) => tiles.TryGetValue(cell, out var scene) && loaded.Contains(scene);
    public WorldCellSnapshot Snapshot(WorldCell cell) => snapshots.TryGetValue(cell, out var current)
        ? current : new(cell, 0, false, default);

    // Main thread only. Observations belong to one activation, even if the same cell is reloaded.
    public bool ReportReadiness(WorldCell cell, ulong activation, WorldCellReadiness readiness)
    {
        var current = Snapshot(cell);
        if (!current.Active || current.Generation != activation) return false;
        snapshots[cell] = current with { Readiness = readiness };
        return true;
    }

    internal void ObserveActivation(WorldCell cell, bool active)
    {
        var current = Snapshot(cell);
        if (current.Active == active) return;
        snapshots[cell] = new(cell, ++generation, active, default);
    }
    private SaveDocument State => state ??= SaveData.ReadDocument(slot) ?? new SaveDocument();
    public void SetState(ulong authorId, WorldCell cell, string value)
    {
        if (authorId == 0 || !tiles.ContainsKey(cell)) throw new ArgumentException("Unknown cell or object");
        State.Set($"v{authorId}", value);
        State.Set($"x{authorId}", cell.X);
        State.Set($"z{authorId}", cell.Z);
        dirty = true;
    }

    public bool GetState(ulong authorId, out WorldCell cell, out string value)
    {
        cell = default;
        value = "";
        if (!State.TryGetLong($"x{authorId}", out long x) || !State.TryGetLong($"z{authorId}", out long z)
            || !State.TryGetString($"v{authorId}", out value)) return false;
        cell = new(checked((int)x), checked((int)z));
        return true;
    }

    public bool Flush()
    {
        if (!dirty) return true;
        try { SaveData.Write(slot, State); dirty = false; return true; }
        catch (Exception ex) { Error = ex.Message; return false; }
    }

    private long Distance(WorldCell c) => Math.Max(Math.Abs((long)c.X-Focus.X), Math.Abs((long)c.Z-Focus.Z));

    // The engine has one scene activation slot. Recompute demand from the latest position
    // rather than enqueuing stale requests on a fast turn. Never cancel another script's load.
    public void Tick(Vector3 target, float dt)
    {
        if (!float.IsFinite(dt) || dt < 0) throw new ArgumentOutOfRangeException(nameof(dt));
        time += dt;
        Focus = CellAt(target);
        Ready = false;
        if (!tiles.ContainsKey(Focus)) { Error = "No cell at destination"; return; }
        var status = SceneManager.LoadState;
        if (status is SceneLoadState.Reading or SceneLoadState.Ready or SceneLoadState.Decoding or SceneLoadState.Activating) return;
        int count = NativeBridge.ReadLoadedHandles(ref sceneHandles);
        loaded.Clear();
        for (int i = 0; i < count; i++)
        {
            var scene = new SceneAsset(sceneHandles[i]);
            if (byScene.TryGetValue(scene, out var cell))
            {
                loaded.Add(scene);
                ObserveActivation(cell, true);
            }
        }
        foreach (var (cell, scene) in tiles)
            if (!loaded.Contains(scene)) ObserveActivation(cell, false);
        if (unloading is { } old)
        {
            unloading = null;
            if (!loaded.Contains(old)) owned.Remove(old);
            else { Error = SceneManager.LastError; retryAt = time + 1; }
        }
        if (pending is { } request)
        {
            pending = null;
            if (loaded.Contains(request)) { owned.Add(request); Activated?.Invoke(byScene[request]); }
            else { Error = SceneManager.LastError; retryAt = time + 1; }
        }
        if (time < retryAt) return;
        SceneAsset? next = null;
        long closest = long.MaxValue;
        foreach (var (cell, scene) in tiles)
        {
            long d = Distance(cell);
            if (demand.TryGetValue(cell,out var until))
            {
                if (until >= time) d=0;
                else demand.Remove(cell);
            }
            if (cell == Focus) d=-1;
            if (d <= RetainRadius || !loaded.Contains(scene)) outside.Remove(scene);
            else outside.TryAdd(scene, time);
            if (d <= ActiveRadius && d < closest && !loaded.Contains(scene)) { closest = d; next = scene; }
        }
        if (next is { } needed)
        {
            if (SceneManager.LoadSceneAsync(needed, SceneLoadMode.Additive)) pending = needed;
            else { Error = SceneManager.LastError; retryAt = time + 1; }
            return;
        }
        Ready = true;
        Error = null;
        foreach (var (scene, left) in outside)
        {
            if (!owned.Contains(scene) || time-left < GraceSeconds) continue;
            if (!Flush()) { retryAt = time + 1; return; }
            if (SceneManager.UnloadScene(scene))
            {
                unloading = scene;
                ObserveActivation(byScene[scene], false);
            }
            else { Error = SceneManager.LastError; retryAt = time + 1; }
            return;
        }
    }
}
