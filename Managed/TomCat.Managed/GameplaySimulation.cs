namespace TomCat;

/// <summary>CPU reference for seeded burst, velocity, gravity and lifetime nodes.</summary>
public sealed class ParticleEffect
{
    public sealed record Node(uint Id,string Op,uint Next);
    public sealed record Definition(int Version,int Count,float Lifetime,float Speed,float Lift,float Gravity,
        float Drag=0,Node[]? Nodes=null,float Interval=0);
    private sealed record Compiled(int Version,Definition[] Programs);
    private ulong handle;
    public bool TrySpawnGpu(Entity owner,GameplayEvent e) => handle!=0 &&
        NativeBridge.SpawnParticles(owner,handle,e.Position,e.Seed);
    private readonly Definition[] programs;
    private Vector3 origin;
    private ulong? step;
    private ulong seed;
    private float age;
    private (int first,int alive) Range(Definition program)
    {
        if (program.Interval==0) return (0,age<program.Lifetime ? program.Count : 0);
        int emitted=(int)Math.Clamp(MathF.Floor(age/program.Interval)+1,0,program.Count);
        int first=(int)Math.Clamp(MathF.Floor((age-program.Lifetime)/program.Interval)+1,0,emitted);
        return (first,emitted-first);
    }
    public int Alive
    {
        get
        {
            if (step==null) return 0;
            int total=0;
            foreach (var program in programs) total+=Range(program).alive;
            return total;
        }
    }
    public static ParticleEffect Load(ulong asset)
    {
        var data=NativeBridge.ReadGameplay<Compiled>(asset,26);
        if (data.Version!=3 || data.Programs==null) throw new InvalidDataException("Missing compiled VFX graph");
        return new ParticleEffect(data.Programs) { handle=asset };
    }
    public ParticleEffect(Definition config) : this(new Definition[] {config}) {}
    private ParticleEffect(Definition[] definitions)
    {
        if (definitions.Length is <1 or >32) throw new InvalidDataException("Invalid stream count");
        int total=0;
        foreach (var config in definitions)
        {
            if (config is null || config.Version is not (1 or 2) || !(config.Drag>=0 && config.Drag<=100) ||
                config.Count is <=0 or >100000 || !(config.Lifetime>0 && config.Lifetime<=120) ||
                !(config.Interval>=0 && config.Interval*(config.Count-1)+config.Lifetime<=600) ||
                !float.IsFinite(config.Lifetime+config.Speed+config.Lift+config.Gravity) || (total+=config.Count)>100000)
                throw new InvalidDataException("Invalid particle burst");
        }
        programs=definitions;
    }
    public void Burst(GameplayEvent e)
    {
        origin=e.Position;
        seed=e.Seed;
        age=0;
        step=e.Step;
    }
    public void Advance(ulong simulationStep,float dt)
    {
        if (step is not ulong previous || simulationStep<=previous) return;
        if (!float.IsFinite(dt) || dt<0) throw new ArgumentOutOfRangeException(nameof(dt));
        step=simulationStep;
        age+=dt;
    }
    public Vector3 Position(int index)
    {
        if (index<0 || step==null) throw new ArgumentOutOfRangeException(nameof(index));
        foreach (var config in programs)
        {
            var (first,alive)=Range(config);
            if (index>=alive) { index-=alive; continue; }
            int i=first+index;
            float t=age-i*config.Interval;
            float angle=((seed&65535)/65536f+(float)i/config.Count)*MathF.Tau;
            bool sphere=config.Nodes is {Length:>=2} && config.Nodes[1].Op=="Sphere";
            float y=sphere ? (unchecked(i*40503)&65535)/32768f-1 : 0;
            float radius=MathF.Sqrt(1-y*y)*config.Speed;
            var velocity=new Vector3(MathF.Sin(angle)*radius,config.Lift+(sphere?y*config.Speed:i%3),MathF.Cos(angle)*radius);
            float travel=config.Drag>.001f ? (1-MathF.Exp(-config.Drag*t))/config.Drag : t;
            return origin+velocity*travel+Vector3.up*(.5f*config.Gravity*t*t);
        }
        throw new ArgumentOutOfRangeException(nameof(index));
    }
}

public readonly record struct Placement(ulong Id, Vector3 Position, float Yaw, int Prototype);
public sealed record PlacementRule(int Version, ulong Seed, int Side, float CellSize, int Prototypes, float MinNormalY=.8f)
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
        if (Version!=1 || Side is <=0 or >256 || !(CellSize>=.001f && CellSize<=10000) ||
            Prototypes is <=0 or >16 || !(MinNormalY>=0 && MinNormalY<=1))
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
