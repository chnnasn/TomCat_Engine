using System;
using TomCat;

namespace PathVillage;

/// <summary>
/// Playable I1/I3 player controller: WASD movement via CharacterController3D,
/// E-key deterministic closest-door interaction, and F-key Spline follow toggle.
/// </summary>
public sealed class PlayerMover : MonoBehaviour
{
    private RegionAgent agent = new(new RouteSettings(),new RegionNetwork([]));
    private bool hasRegions;
    private WorldCell RegionAt(Vector3 p) => new(0,hasRegions && p.Z>=3 ? 1 : 0);
    private void Plan(Vector3 target) =>
        agent.SetDestination(RegionAt(Entity.GetComponent<Transform>().Position),RegionAt(target),target);
    private bool navTest;
    private RoomRoute? rooms;
    private int leg;
    private SceneInstanceHandle targetInstance;
    public bool UseNavigation = true;
    public float MoveSpeed = 5.5f;
    public float InteractRadius = 3.0f;
    public bool FollowSplineMode { get; private set; }
    public Vector3? MapWaypoint { get; private set; }
    public ulong SelectedMapTarget { get; private set; }

    public string ActiveHint { get; private set; } = string.Empty;

    // The sample publishes a single village road. Upload its world-space line only
    // when the curve changes, and never connect separate paths in a batch.
    private LineRenderer? roadLine;
    private ulong roadPublication;
    private RuntimeBatch.BatchReadAction<SplineSamplePoint>? readRoad;

    public void Start()
    {
        navTest=Application.HasTestArgument("nav-qa");
        if (Application.HasTestArgument("room-qa")) rooms=new RoomRoute(Entity);
        try
        {
            const ulong asset = 821000000000000098UL;
            agent = new RegionAgent(RouteSettings.Load(asset),RegionNetwork.Load(asset),rooms);
            hasRegions=true;
        }
        catch (Exception ex)
        {
            if (navTest || rooms!=null) throw;
            Log.Info($"[Village] Using default navigation settings. {ex.Message}");
        }
        if (navTest)
        {
            MapWaypoint=new Vector3(4,0,5);
            Plan(MapWaypoint.Value);
        }
        if (rooms!=null)
        {
            MapWaypoint=new Vector3(2,0,9.5f);
            agent.SetDestination(new(0,0),new(1,1),MapWaypoint.Value);
        }
        var road = World.Find("VillageRoad");
        if (road is not null && road.HasComponent<LineRenderer>())
        {
            roadLine = road.GetComponent<LineRenderer>();
            readRoad = UpdateRoad;
        }
    }

    private void UpdateRoad(ReadOnlySpan<SplineSamplePoint> samples, uint version, ulong publication)
    {
        if (publication == roadPublication || roadLine is null || !roadLine.Entity.IsValid) return;
        roadPublication = publication;
        if (samples.Length < 2) { roadLine.ClearPositions(); return; }
        for (int i = 1; i < samples.Length; ++i)
            if (samples[i].Distance <= samples[i - 1].Distance) { roadLine.ClearPositions(); return; }
        var points = new Vector3[samples.Length];
        for (int i = 0; i < samples.Length; ++i)
            points[i] = new Vector3(samples[i].PosX, samples[i].PosY + 0.04f, samples[i].PosZ);
        roadLine.SetPositions(points, worldSpace: true);
    }

    public void Update()
    {
        if (readRoad is not null) RuntimeBatch.ReadSplineSamples(readRoad);
        while (RuntimeBatch.TryTakeCommand(Entity, out var command))
        {
            if (command.CommandType is 100 or 101)
            {
                SelectedMapTarget = command.TargetInstanceId;
                targetInstance = new SceneInstanceHandle(((ulong)command.TargetGeneration<<32) | (uint)command.TargetInstanceId);
                MapWaypoint = new Vector3(command.Param0, 0, command.Param1);
                Plan(MapWaypoint.Value);
                if (FollowSplineMode && RuntimeBatch.SetSplineFollowing(Entity, false)) FollowSplineMode = false;
            }
        }
        if (Input.WasKeyPressed(KeyCode.F) && RuntimeBatch.SetSplineFollowing(Entity, !FollowSplineMode))
        {
            FollowSplineMode = !FollowSplineMode;
            agent.Cancel();
            MapWaypoint = null;
        }

        DoorController? nearest = FindNearestDoor();
        ActiveHint = nearest is not null ? nearest.PromptText : string.Empty;

        if (nearest is not null)
        {
            if (Input.WasKeyPressed(KeyCode.L)) nearest.SetLocked(!nearest.Locked);
            if (Input.WasKeyPressed(KeyCode.K)) nearest.ResetState();
        }
        if (Input.WasKeyPressed(KeyCode.E) && nearest is not null)
        {
            nearest.TryInteract(Entity);
        }

        if (FollowSplineMode)
            return;

        float x = 0.0f;
        float z = 0.0f;
        if (Input.IsKeyHeld(KeyCode.W) || Input.IsKeyHeld(KeyCode.Up)) z += 1.0f;
        if (Input.IsKeyHeld(KeyCode.S) || Input.IsKeyHeld(KeyCode.Down)) z -= 1.0f;
        if (Input.IsKeyHeld(KeyCode.D) || Input.IsKeyHeld(KeyCode.Right)) x += 1.0f;
        if (Input.IsKeyHeld(KeyCode.A) || Input.IsKeyHeld(KeyCode.Left)) x -= 1.0f;

        // Pick exactly one movement source. Manual input cancels the current route.
        float maxDistance = float.MaxValue;
        if (x != 0 || z != 0) { agent.Cancel(); MapWaypoint = null; }
        else if (MapWaypoint is Vector3 target)
        {
            if (targetInstance.IsValid && !SceneInstances.IsAlive(Entity,targetInstance))
            {
                MapWaypoint=null;
                SelectedMapTarget=0;
                agent.Cancel();
                return;
            }
            var pos = Entity.GetComponent<Transform>().Position;
            if (UseNavigation)
            {
                var state=agent.Steer(Entity,pos,Time.unscaledTimeAsDouble,out target);
                if (state==RouteState.Waiting) { ActiveHint="Planning route"; return; }
                if (state==RouteState.Blocked) { ActiveHint="Path blocked"; if (navTest || rooms!=null) {
                    Log.Info($"[Village] blocked at {pos.X}/{pos.Z} in {agent.Current}");
                    Application.Quit(2);
                } return; }
                if (state==RouteState.Arrived)
                {
                    if (rooms!=null)
                    {
                        if (leg==0 && agent.Crossings==2)
                        {
                            ++leg;
                            MapWaypoint=new Vector3(10,0,9.5f);
                            agent.SetDestination(agent.Current,new(2,1),MapWaypoint.Value);
                            return;
                        }
                        bool ok=leg==1 && agent.Crossings==2 && MathF.Abs(pos.X-10)<.11f &&
                            MathF.Abs(pos.Z-9.5f)<.11f && rooms.Complete();
                        Log.Info($"[Village] streamed rooms={ok} crossings={agent.Crossings} XZ={pos.X:F2}/{pos.Z:F2}");
                        Application.Quit(ok ? 0 : 2);
                        return;
                    }
                    if (navTest)
                    {
                        Log.Info($"[Village] crossings={agent.Crossings}");
                        Log.Info($"[Village] reached {pos.X:F2}/{pos.Z:F2}");
                        Application.Quit(agent.Crossings==1 && MathF.Abs(pos.X-4)<.11f && MathF.Abs(pos.Z-5)<.11f ? 0 : 2);
                    }
                    MapWaypoint=null;
                    return;
                }
            }
            x = target.X - pos.X;
            z = target.Z - pos.Z;
            maxDistance = MathF.Sqrt(x * x + z * z);
            if (!UseNavigation && maxDistance < 0.08f) { MapWaypoint = null; return; }
        }
        float lenSq = x * x + z * z;
        if (lenSq <= 1e-5f)
            return;

        float invLen = 1.0f / (float)Math.Sqrt(lenSq);
        float dt = Time.DeltaTime;
        float distance = MathF.Min(maxDistance, MoveSpeed * dt);
        Vector3 move = new Vector3(x * invLen * distance, 0.0f, z * invLen * distance);

        if (Entity.HasComponent<CharacterController3D>())
        {
            Entity.GetComponent<CharacterController3D>().Move(move, dt);
        }
        else if (Entity.HasComponent<Transform>())
        {
            var tr = Entity.GetComponent<Transform>();
            tr.Position = new Vector3(tr.Position.X + move.X, tr.Position.Y, tr.Position.Z + move.Z);
        }
    }

    private DoorController? FindNearestDoor()
    {
        if (!Entity.HasComponent<Transform>())
            return null;
        Vector3 myPos = Entity.GetComponent<Transform>().Position;
        float bestDistSq = InteractRadius * InteractRadius;
        DoorController? best = null;
        ulong bestId = ulong.MaxValue;

        var doors = DoorController.ActiveDoors;
        for (int i = 0; i < doors.Count; ++i)
        {
            DoorController d = doors[i];
            if (d is null || !d.Entity.IsValid || !d.Entity.HasComponent<Transform>())
                continue;
            Vector3 p = d.Entity.GetComponent<Transform>().Position;
            float dx = p.X - myPos.X;
            float dz = p.Z - myPos.Z;
            float distSq = dx * dx + dz * dz;
            if (distSq > d.InteractionRange * d.InteractionRange)
                continue;
            if (distSq < bestDistSq - 1e-4f || (Math.Abs(distSq - bestDistSq) <= 1e-4f && d.Entity.Id < bestId))
            {
                bestDistSq = distSq;
                best = d;
                bestId = d.Entity.Id;
            }
        }
        return best;
    }
}
