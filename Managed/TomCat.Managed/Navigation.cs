using TomCat.Interop;
using System.Runtime.InteropServices;

namespace TomCat;

public static class Navigation
{
    /// <summary>Returns a complete route over static box colliders, or zero for blocked or incomplete paths.</summary>
    public static int FindPath(Entity agent, Vector3 target, Span<Vector3> corners)
        => NativeBridge.FindPath(agent, target, corners);
}

public enum RouteState { Idle, Moving, Waiting, Blocked, Arrived }

public sealed record RouteSettings(int Version=1, float Arrival=.1f, float Repath=.35f,
    float ProgressWindow=.75f, float MinimumProgress=.1f, int RetryLimit=3)
{
    public static RouteSettings Load(ulong asset) => NativeBridge.ReadGameplay<RouteSettings>(asset,23);
}

/// <summary>Agent produces one steering target. Only the caller moves the character.</summary>
public sealed class NavigationAgent
{
    private readonly RouteSettings settings;
    private readonly Vector3[] corners = new Vector3[512];
    private int corner, count, failures, stalls;
    private double nextPlan, nextCheck;
    private Vector3 destination, previous;
    public RouteState State { get; private set; }
    public NavigationAgent(RouteSettings settings)
    {
        if (settings.Version != 1 || !(settings.Arrival > 0 && settings.Arrival <= 5) ||
            !(settings.Repath >= .05f && settings.Repath <= 60) ||
            !(settings.ProgressWindow >= settings.Repath && settings.ProgressWindow <= 120) ||
            !(settings.MinimumProgress > 0 && settings.MinimumProgress <= 10) || settings.RetryLimit is <1 or >100)
            throw new InvalidDataException("Invalid navigation settings");
        this.settings = settings;
    }
    public void Cancel() => State = RouteState.Idle;
    public void SetDestination(Vector3 target)
    {
        if (!float.IsFinite(target.X+target.Y+target.Z)) throw new ArgumentOutOfRangeException(nameof(target));
        destination = target;
        State = RouteState.Waiting;
        corner = count = failures = stalls = 0;
        nextPlan = nextCheck = 0;
    }
    private static float Distance(Vector3 a,Vector3 b)
    {
        float x=a.X-b.X, z=a.Z-b.Z;
        return MathF.Sqrt(x*x+z*z);
    }
    public RouteState Steer(Entity owner, Vector3 position, double now, out Vector3 aim)
    {
        aim = position;
        if (State is RouteState.Idle or RouteState.Arrived or RouteState.Blocked) return State;
        if (Distance(position,destination)<=settings.Arrival) return State=RouteState.Arrived;
        if (now>=nextCheck)
        {
            if (nextCheck>0 && State==RouteState.Moving && Distance(previous,position)<settings.MinimumProgress)
            {
                if (++stalls>=settings.RetryLimit) return State=RouteState.Blocked;
                nextPlan = 0;
            }
            else stalls=0;
            previous=position;
            nextCheck=now+settings.ProgressWindow;
        }
        if (now>=nextPlan)
        {
            count=Navigation.FindPath(owner,destination,corners);
            corner=0;
            nextPlan=now+settings.Repath;
            if (count==0)
                return State=++failures>=settings.RetryLimit ? RouteState.Blocked : RouteState.Waiting;
            failures=0;
        }
        if (count==0) return State=RouteState.Waiting;
        while (corner<count && Distance(position,corners[corner])<=settings.Arrival) ++corner;
        // A snapped endpoint can lie on the wrong side of a portal or wall.
        if (corner==count) return State=RouteState.Blocked;
        aim=corners[corner];
        return State=RouteState.Moving;
    }
}

internal static unsafe partial class NativeBridge
{
    [StructLayout(LayoutKind.Sequential)]
    internal struct NavigationApi
    {
        public uint Version, Size;
        public delegate* unmanaged[Cdecl]<NativeEntityHandleV1,NativeVector3,NativeVector3*,uint,uint*,int> Find;
    }
    private static NavigationApi s_navigation;
    internal static int FindPath(Entity agent, Vector3 target, Span<Vector3> corners)
    {
        EnsureMainThread();
        if (s_navigation.Find == null || corners.IsEmpty) return 0;
        Span<NativeVector3> result = stackalloc NativeVector3[Math.Min(512, corners.Length)];
        uint count = 0;
        fixed (NativeVector3* p = result)
            Check(s_navigation.Find(ToNative(agent), ToNative(target), p, (uint)result.Length, &count), "Navigation.FindPath");
        for (int i = 0; i < count; ++i) corners[i] = new(result[i].X, result[i].Y, result[i].Z);
        return (int)count;
    }
}
