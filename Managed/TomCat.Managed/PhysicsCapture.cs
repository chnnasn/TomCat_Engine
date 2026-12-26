namespace TomCat;

public readonly record struct BodySample(ulong Id, Vector3 Position, Vector3 Velocity, uint Contacts);

/// <summary>Bounded fixed-step snapshots. Each step is independently readable after loading.</summary>
public sealed class PhysicsCapture
{
    private readonly SortedDictionary<ulong,BodySample[]> frames = new();
    private readonly int budget;
    private int used;
    public ulong Dropped { get; private set; }
    public int Count => frames.Count;
    public PhysicsCapture(int maxBodies = 300000)
    {
        if (maxBodies is <=0 or >2000000) throw new ArgumentOutOfRangeException(nameof(maxBodies));
        budget=maxBodies;
    }
    public void Record(ulong step, ReadOnlySpan<BodySample> bodies)
    {
        if (bodies.IsEmpty || bodies.Length>budget || frames.Count>0 && step<=frames.Last().Key)
            throw new ArgumentException("Expected increasing simulation steps within capture budget.");
        while (used+bodies.Length>budget || frames.Count>=65536)
        {
            var oldest=frames.First();
            used-=oldest.Value.Length;
            frames.Remove(oldest.Key);
            Dropped++;
        }
        frames.Add(step,bodies.ToArray());
        used+=bodies.Length;
    }
    public ReadOnlySpan<BodySample> At(ulong step) => frames.GetValueOrDefault(step);
    public void Save(string path)
    {
        var file=Path.GetFullPath(path);
        var temp=file+"."+Guid.NewGuid().ToString("N")+".tmp";
        try
        {
            using (var stream=new FileStream(temp,FileMode.CreateNew,FileAccess.Write,FileShare.None))
            using (var w=new BinaryWriter(stream))
            {
                w.Write(0x50434354u); w.Write(1); w.Write(Count); w.Write(Dropped);
                foreach (var (step, samples) in frames)
                {
                    w.Write(step); w.Write(samples.Length);
                    foreach (var b in samples)
                    {
                        w.Write(b.Id);
                        w.Write(b.Position.X); w.Write(b.Position.Y); w.Write(b.Position.Z);
                        w.Write(b.Velocity.X); w.Write(b.Velocity.Y); w.Write(b.Velocity.Z);
                        w.Write(b.Contacts);
                    }
                }
                stream.Flush(true);
            }
            File.Move(temp,file,true);
        }
        finally { if (File.Exists(temp)) File.Delete(temp); }
    }
    public static PhysicsCapture Load(string path)
    {
        using var r=new BinaryReader(File.OpenRead(path));
        if (r.ReadUInt32()!=0x50434354u || r.ReadInt32()!=1) throw new InvalidDataException("Unknown capture");
        int count=r.ReadInt32();
        if (count is <0 or >65536) throw new InvalidDataException("Invalid frame count");
        var capture=new PhysicsCapture(2000000) { Dropped=r.ReadUInt64() };
        ulong last=0;
        for (int i=0;i<count;i++)
        {
            ulong step=r.ReadUInt64();
            int n=r.ReadInt32();
            if (n<=0 || n>capture.budget-capture.used || i>0 && step<=last ||
                n*36L>r.BaseStream.Length-r.BaseStream.Position) throw new InvalidDataException("Invalid frame");
            var samples=new BodySample[n];
            for (int j=0;j<n;j++) samples[j]=new(r.ReadUInt64(),
                new(r.ReadSingle(),r.ReadSingle(),r.ReadSingle()),
                new(r.ReadSingle(),r.ReadSingle(),r.ReadSingle()),r.ReadUInt32());
            capture.frames.Add(step,samples);
            capture.used+=n;
            last=step;
        }
        if (r.BaseStream.Position!=r.BaseStream.Length) throw new InvalidDataException("Trailing capture data");
        return capture;
    }
}
