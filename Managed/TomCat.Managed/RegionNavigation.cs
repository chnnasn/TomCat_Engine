namespace TomCat;

public readonly record struct PortalPoint(float X, float Y, float Z)
{
    public Vector3 Position => new(X,Y,Z);
}

public sealed record RegionPortal(int Id, WorldCell From, WorldCell To, PortalPoint Entry,
    PortalPoint Exit, float Cost=1, bool Bidirectional=true, bool Enabled=true);

/// <summary>Shared topology. Doors change connectivity, agents keep their own route and failures.</summary>
public sealed class RegionNetwork
{
    private sealed record Definition(int Version, RegionPortal[]? Portals);
    private readonly Dictionary<WorldCell,List<RegionPortal>> edges = new();
    private readonly Dictionary<int,bool> enabled = new();
    public ulong Revision { get; private set; }

    public static RegionNetwork Load(ulong asset)
    {
        var data = NativeBridge.ReadGameplay<Definition>(asset,23);
        if (data.Version != 1) throw new InvalidDataException("Unsupported navigation version");
        return new(data.Portals ?? []);
    }

    public RegionNetwork(IEnumerable<RegionPortal> portals)
    {
        void Add(RegionPortal edge)
        {
            if (!edges.TryGetValue(edge.From,out var list)) edges[edge.From] = list = new();
            list.Add(edge);
        }
        foreach (var p in portals)
        {
            if (p is null || p.Id <= 0 || p.From == p.To || !(p.Cost > 0) || !float.IsFinite(p.Cost)
                || !float.IsFinite(p.Entry.X+p.Entry.Y+p.Entry.Z+p.Exit.X+p.Exit.Y+p.Exit.Z)
                || !enabled.TryAdd(p.Id,p.Enabled))
                throw new InvalidDataException("Invalid navigation portal");
            Add(p);
            if (p.Bidirectional) Add(p with { From=p.To, To=p.From, Entry=p.Exit, Exit=p.Entry });
        }
        foreach (var list in edges.Values) list.Sort((a,b)=>a.Id.CompareTo(b.Id));
    }

    public void SetEnabled(int id,bool value)
    {
        if (enabled[id] == value) return;
        enabled[id] = value;
        ++Revision;
    }

    public RegionPortal[]? FindRoute(WorldCell start,WorldCell goal,IReadOnlySet<int>? excluded=null)
    {
        if (start == goal) return [];
        var queue = new PriorityQueue<WorldCell,(double Cost,long Order)>();
        var costs = new Dictionary<WorldCell,double> { [start]=0 };
        var previous = new Dictionary<WorldCell,RegionPortal>();
        long order=0;
        queue.Enqueue(start,(0,order));
        while (queue.TryDequeue(out var cell,out var priority))
        {
            if (priority.Cost != costs[cell]) continue;
            if (cell == goal)
            {
                var path = new List<RegionPortal>();
                while (cell != start)
                {
                    var step = previous[cell];
                    path.Add(step);
                    cell = step.From;
                }
                path.Reverse();
                return path.ToArray();
            }
            if (!edges.TryGetValue(cell,out var candidates)) continue;
            foreach (var edge in candidates)
            {
                if (!enabled[edge.Id] || excluded?.Contains(edge.Id)==true) continue;
                double next = priority.Cost+edge.Cost;
                if (costs.TryGetValue(edge.To,out double cost) && cost <= next) continue;
                previous[edge.To]=edge;
                costs[edge.To]=next;
                queue.Enqueue(edge.To,(next,++order));
            }
        }
        return null;
    }
}

/// <summary>Alternative providers may stream repeatable rooms rather than additive scenes.</summary>
public interface IRegionStreaming
{
    bool RequestCell(WorldCell cell);
    WorldCellSnapshot Snapshot(WorldCell cell);
}

/// <summary>Steer to each entrance and exit using local navigation. No teleportation.</summary>
public sealed class RegionAgent
{
    private readonly NavigationAgent local;
    private readonly RegionNetwork network;
    private readonly IRegionStreaming? world;
    private readonly HashSet<int> failed = new();
    private RegionPortal[]? route;
    private WorldCell goal;
    private Vector3 destination;
    private int index;
    private bool active, crossing;
    private ulong revision, sourceGeneration, nextGeneration;
    public WorldCell Current { get; private set; }
    public int Crossings { get; private set; }
    public RegionAgent(RouteSettings settings, RegionNetwork network, IRegionStreaming? world=null)
    {
        local=new(settings);
        this.network=network;
        this.world=world;
    }
    public void Cancel() { active=false; local.Cancel(); route=null; }
    public void SetDestination(WorldCell from,WorldCell to,Vector3 position)
    {
        if (!float.IsFinite(position.X+position.Y+position.Z)) throw new ArgumentOutOfRangeException(nameof(position));
        Current=from;
        goal=to;
        destination=position;
        Crossings=0;
        active=true;
        Replan(true);
    }
    private void Replan(bool reset)
    {
        if (reset) failed.Clear();
        revision=network.Revision;
        route=network.FindRoute(Current,goal,failed);
        index=0;
        crossing=false;
        local.Cancel();
    }
    public RouteState Steer(Entity owner,Vector3 position,double now,out Vector3 aim)
    {
        aim=position;
        if (!active) return RouteState.Idle;
        if (revision!=network.Revision) Replan(true);
        if (route is null) return RouteState.Blocked;
        var step=index<route.Length ? route[index] : null;
        if (world != null)
        {
            var next=step?.To ?? Current;
            if (!world.RequestCell(Current) || !world.RequestCell(next)) return RouteState.Blocked;
            var source=world.Snapshot(Current);
            var target=world.Snapshot(next);
            if (sourceGeneration!=source.Generation || nextGeneration!=target.Generation)
            {
                local.Cancel();
                sourceGeneration=source.Generation;
                nextGeneration=target.Generation;
            }
            if (!source.Traversable || (crossing && !target.Traversable))
            {
                local.Cancel();
                return RouteState.Waiting;
            }
        }
        var waypoint=step is null ? destination : crossing ? step.Exit.Position : step.Entry.Position;
        if (local.State==RouteState.Idle) local.SetDestination(waypoint);
        var state=local.Steer(owner,position,now,out aim);
        if (step is null) return state;
        if (state==RouteState.Blocked)
        {
            failed.Add(step.Id);
            Replan(false);
            return route is null ? RouteState.Blocked : RouteState.Waiting;
        }
        if (state!=RouteState.Arrived) return state;
        if (crossing)
        {
            Current=step.To;
            ++index;
            ++Crossings;
        }
        crossing=!crossing;
        local.Cancel();
        return RouteState.Waiting;
    }
}
