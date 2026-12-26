namespace TomCat;

/// <summary>CPU reference for seeded burst, velocity, gravity and lifetime nodes.</summary>
public sealed class ParticleEffect
{
    public sealed record Definition(int Version,int Count,float Lifetime,float Speed,float Lift,float Gravity);
    private readonly Definition config;
    private readonly Vector3[] velocities;
    private Vector3 origin;
    private ulong? step;
    private float age;
    public int Alive => age < config.Lifetime ? velocities.Length : 0;
    public static ParticleEffect Load(ulong asset) => new(NativeBridge.ReadGameplay<Definition>(asset,26));
    public ParticleEffect(Definition config)
    {
        if (config.Version!=1 || config.Count is <=0 or >100000 || !(config.Lifetime>0) ||
            !float.IsFinite(config.Lifetime+config.Speed+config.Lift+config.Gravity))
            throw new InvalidDataException("Invalid particle burst");
        this.config=config;
        velocities=new Vector3[config.Count];
        age=config.Lifetime;
    }
    public void Burst(GameplayEvent e)
    {
        origin=e.Position;
        float rotation=(e.Seed&65535)*MathF.Tau/65536;
        for (int i=0;i<velocities.Length;i++)
        {
            float angle=rotation+i*MathF.Tau/velocities.Length;
            velocities[i]=new(MathF.Sin(angle)*config.Speed,config.Lift+i%3,MathF.Cos(angle)*config.Speed);
        }
        age=0;
        step=e.Step;
    }
    public void Advance(ulong simulationStep,float dt)
    {
        if (step is ulong previous && simulationStep<=previous) return;
        if (!float.IsFinite(dt) || dt<0) throw new ArgumentOutOfRangeException(nameof(dt));
        step=simulationStep;
        age+=dt;
    }
    public Vector3 Position(int i) => origin+velocities[i]*age+Vector3.up*(.5f*config.Gravity*age*age);
}

public readonly record struct Placement(ulong Id, Vector3 Position, float Yaw, int Prototype);
public sealed record PlacementRule(int Version, ulong Seed, int Side, float CellSize, int Prototypes)
{
    public static PlacementRule Load(ulong asset) => NativeBridge.ReadGameplay<PlacementRule>(asset,27);
    private static ulong Mix(ulong x)
    {
        unchecked
        {
            x=(x^(x>>30))*0xbf58476d1ce4e5b9UL;
            x=(x^(x>>27))*0x94d049bb133111ebUL;
            return x^(x>>31);
        }
    }
    // One owner per half-open world cell. The terrain callback rejects holes and exclusions.
    public IEnumerable<Placement> Generate(int tileX, int tileZ, Func<float,float,float?> sample,
        CancellationToken cancel=default)
    {
        if (Version!=1 || Side is <=0 or >1024 || !(CellSize>0) || !float.IsFinite(CellSize) || Prototypes<=0)
            throw new InvalidDataException("Invalid placement rule");
        for (int z=0; z<Side; ++z)
        for (int x=0; x<Side; ++x)
        {
            cancel.ThrowIfCancellationRequested();
            int gx=checked(tileX*Side+x), gz=checked(tileZ*Side+z);
            ulong id=Mix((((ulong)(uint)gx<<32)|(uint)gz)^Seed);
            float px=(gx+(id&65535)/65536f)*CellSize;
            float pz=(gz+((id>>16)&65535)/65536f)*CellSize;
            if (sample(px,pz) is float y && float.IsFinite(y))
                yield return new(id,new(px,y,pz),((id>>32)&65535)*MathF.Tau/65536,(int)(Mix(id)%(ulong)Prototypes));
        }
    }
}

public readonly record struct MotionFeature(ulong Clip,int Frame,float Speed,float Turn,float TrajectoryX,
    float TrajectoryZ,int Foot);
public sealed class MotionDatabase
{
    public sealed record Definition(int Version, MotionFeature[] Poses);
    private readonly MotionFeature[] poses;
    public static MotionDatabase Load(ulong asset) => new(NativeBridge.ReadGameplay<Definition>(asset,28));
    public MotionDatabase(Definition data)
    {
        if (data.Version!=1 || data.Poses is not {Length: >0} ||
            data.Poses.Any(p=>p.Clip==0 || p.Frame<0 || !float.IsFinite(p.Speed+p.Turn+p.TrajectoryX+p.TrajectoryZ)))
            throw new InvalidDataException("Invalid motion samples");
        poses=data.Poses.OrderBy(p=>p.Clip).ThenBy(p=>p.Frame).ToArray();
    }
    public MotionFeature Match(MotionFeature query, MotionFeature? current, double secondsSinceSwitch)
    {
        static float Sq(float x) => x*x;
        float Cost(MotionFeature p) => Sq(p.Speed-query.Speed)+Sq(p.Turn-query.Turn)+
            Sq(p.TrajectoryX-query.TrajectoryX)+Sq(p.TrajectoryZ-query.TrajectoryZ)+(p.Foot==query.Foot?0:4);
        MotionFeature best=poses[0];
        float score=Cost(best);
        for (int i=1; i<poses.Length; i++)
        {
            float cost=Cost(poses[i]);
            if (cost<score) { score=cost; best=poses[i]; }
        }
        if (current is MotionFeature playing && (secondsSinceSwitch<.15 || score>=.9f*Cost(playing))) return playing;
        return best;
    }
}
