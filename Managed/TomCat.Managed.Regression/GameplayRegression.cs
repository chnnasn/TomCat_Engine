using TomCat;

namespace TomCat.Managed.Regression;

internal static unsafe partial class Program
{
    private sealed class TestSeat(uint slot, Queue<int> buttons) : IGamepadPlayer
    {
        public uint PlayerSlot => slot;
        public int PairedGamepad { get; set; } = -1;
        public void UnpairGamepad() => PairedGamepad=-1;
        public bool TryJoinGamepad(uint button)
        {
            if (!buttons.TryDequeue(out int device)) return false;
            PairedGamepad=device;
            return true;
        }
    }

    private static void VerifyGameplay()
    {
        var buttons=new Queue<int>([3,1]);
        var first=new TestSeat(1,buttons);
        var second=new TestSeat(2,buttons);
        var lobby=new PlayerInputManager([second,first]);
        int changes=0;
        lobby.Changed+=(_,_,_)=>++changes;
        lobby.Poll();
        lobby.Poll();
        Check(changes==2 && first.PairedGamepad==3 && second.PairedGamepad==1,"Join order or duplicate join");
        first.PairedGamepad=-1;
        buttons.Enqueue(5);
        lobby.Poll();
        Check(lobby.State(1)==PlayerDeviceState.Disconnected && buttons.Count==1,"Lost disconnected seat");
        first.PairedGamepad=4;
        lobby.Poll();
        lobby.Leave(2);
        lobby.Poll();
        Check(changes==6 && second.PairedGamepad==5 && first.PairedGamepad==4,"Leave/rejoin failed");
        var start=new WorldCell(0,0);
        var via=new WorldCell(1,0);
        var goal=new WorldCell(2,0);
        var network=new RegionNetwork([
            new(1,start,goal,default,default,5,false),
            new(2,start,via,default,default),
            new(3,via,goal,default,default)]);
        Check(network.FindRoute(start,goal) is [{Id:2},{Id:3}],"Portal cost ignored");
        network.SetEnabled(2,false);
        Check(network.FindRoute(goal,start)==null && network.FindRoute(start,goal) is [{Id:1}],"One-way portal reversed");
        var partition=new WorldPartition("portals",[new(start,new(1)),new(goal,new(2))]);
        var traveler=new RegionAgent(new(),network,partition);
        traveler.SetDestination(start,goal,default);
        var ready=new WorldCellReadiness(true,true,true,WorldVisualState.Headless);
        partition.ObserveActivation(start,true);
        partition.ReportReadiness(start,partition.Snapshot(start).Generation,ready);
        RouteState Step() => traveler.Steer(null!,default,0,out _);
        Check(Step()==RouteState.Waiting && Step()==RouteState.Waiting && traveler.Current==start,"Entered unloaded region");
        partition.ObserveActivation(goal,true);
        var generation=partition.Snapshot(goal).Generation;
        partition.ReportReadiness(goal,generation,ready with {CollisionReady=false});
        Check(Step()==RouteState.Waiting && traveler.Current==start,"Entered missing collision");
        network.SetEnabled(1,false);
        Check(Step()==RouteState.Blocked,"Closed portal still traversable");
        network.SetEnabled(1,true);
        partition.ReportReadiness(goal,generation,ready);
        Check(Step()==RouteState.Waiting && Step()==RouteState.Waiting && Step()==RouteState.Arrived
            && traveler.Crossings==1 && traveler.Current==goal,"Failed to resume after loading");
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

        var rate=new ParticleEffect(new(2,3,.125f,2,1,0,Interval:.25f));
        rate.Burst(e);
        Check(rate.Alive==1,"Rate started with all particles");
        rate.Advance(9,.125f);
        Check(rate.Alive==0,"Expired particle stayed in compact range");
        rate.Advance(10,.125f);
        Check(rate.Alive==1 && rate.Position(0)==e.Position,"Rate failed to reuse range");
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
