using TomCat;

namespace TomCat.Managed.Regression;

internal static unsafe partial class Program
{
    private static void VerifyGameplay()
    {
        var memory=new Perception();
        var p=new Vector3(1,0,0);
        Check(!memory.Observe(1,2,default,p,Sense.Sight,10,0,1),"Occluded target detected");
        Check(memory.Observe(1,2,default,p,Sense.Noise,2,0,1),"Noise lost");
        Check(memory.Best(.5)?.Position==p && memory.Best(1.01)==null,"Last heard position did not expire");
        Check(!memory.Observe(1,1,default,p,Sense.Damage,10,1,1),"Stale generation overwrote memory");
        var tree=new BehaviorTree(new(1,new("Selector","Root",[
            new("Sequence","Combat",[new("Condition","Visible"),new("Task","Chase")]),new("Task","Return")])));
        var a=new BehaviorTree.Runner(tree);
        var b=new BehaviorTree.Runner(tree);
        a.Blackboard["Visible"]=true;
        Check(a.Tick()=="Chase" && b.Tick()=="Return","Shared blackboard");
        int canceled=0;
        a.Interrupted+=_=>canceled++;
        a.Blackboard["Visible"]=false;
        a.Tick(); a.Tick();
        Check(canceled==1,"Behavior interrupted more than once");

        var e=new GameplayEvent(7,1,2,1,"Hit",p,8);
        var events=new GameplayEvents();
        Check(events.Publish(e) && !events.Publish(e),"Duplicate effect");
        var burst=new ParticleEffect(new(1,8,.25f,2,2,-10));
        burst.Burst(e); burst.Advance(8,.1f);
        var pos=burst.Position(0);
        burst.Advance(8,.1f);
        Check(burst.Position(0)==pos,"Second camera advanced effects");
        burst.Advance(9,.2f);
        Check(burst.Alive==0,"Expired particles remained active");

        var pcg=new PlacementRule(1,99,8,2,3);
        var tiles=Enumerable.Range(0,49).ToArray();
        Placement[] Run(int i) => pcg.Generate(i%7-3,i/7-3,(x,z)=>Math.Abs(x)<1 ? null : z).ToArray();
        var sorted=tiles.SelectMany(Run).OrderBy(t=>t.Id).ToArray();
        var reverse=tiles.Reverse().AsParallel().SelectMany(Run).OrderBy(t=>t.Id).ToArray();
        Check(sorted.SequenceEqual(reverse) && sorted.DistinctBy(t=>t.Id).Count()==sorted.Length,
            "PCG tile order or seam mismatch");
        var stop=new MotionFeature(1,0,0,0,0,0,1);
        var run=stop with { Clip=2,Speed=6,TrajectoryZ=4 };
        var db=new MotionDatabase(new(1,[stop,run]));
        Check(db.Match(run,stop,.1)==stop && db.Match(run,stop,.2)==run,"Motion switch hysteresis");

        var capture=new PhysicsCapture(100);
        for (ulong i=0;i<110;i++) capture.Record(i,[new BodySample(i,new(i,0,0),p,1)]);
        var path=Path.Combine(Path.GetTempPath(),Guid.NewGuid()+".tcphyscap");
        try
        {
            capture.Save(path);
            var decoded=PhysicsCapture.Load(path);
            Check(decoded.Dropped==10 && decoded.At(9).IsEmpty,"Capture budget failed");
            for (ulong i=0;i<100;i++)
            {
                ulong step=10+(i*37)%100;
                Check(decoded.At(step).SequenceEqual(capture.At(step)),"Capture seek mismatch");
            }
            using (var file=File.OpenWrite(path)) file.SetLength(file.Length-1);
            try { PhysicsCapture.Load(path); Check(false,"Truncated capture accepted"); }
            catch (InvalidDataException) { }
        }
        finally { File.Delete(path); }
    }
}
