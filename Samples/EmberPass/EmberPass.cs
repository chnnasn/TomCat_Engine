using System;
using TomCat;
using TomCat.Generated;

// Build.py inserts the move table before cooking. Local Y is up, forward is +Z.
public sealed class EmberPass : MonoBehaviour
{
    public AssetRef<AnimationMontageAsset> Blade;
    private readonly record struct Move(string Name, int Damage, float Reach);
    private static readonly Move[] Moves = { /*PROFILE*/ };
    private const float Chase = /*SPEED*/2.8f, Sight = /*SIGHT*/12f;
    // Keep the original WorldPartition document key so existing story saves still load.
    private const string QuestKey = "v410";
    private static readonly Vector3[] Route = {
        new(248,20,240), new(256,18.8f,256), new(264,20,266), new(264,14,293),
        new(264,20,266), new(264,20,250), new(246.5f,20,264), new(248,20,240)
    };
    private static readonly string[] Goals = {
        "Take the oath at camp", "Clear the ford", "Break the seal", "Recover the ember",
        "Escape the crypt", "Survive the ambush", "Light the beacon", "Return to camp"
    };
    private enum Mind { Watch, Chase, Windup, Recover, Broken, Return, Dead }
    private sealed class Guard
    {
        public Transform Body = null!, Bar = null!, Back = null!;
        public MeshRenderer Fill = null!;
        public int Max;
        public bool Enraged;
        public Animator3D Anim = null!;
        public Vector3 Home, Facing;
        public Mind State = Mind.Dead;
        public float Delay, Blocked;
        public int HP, Armor, Index;
        public bool Elite;
        public readonly Perception Senses = new();
        public BehaviorTree.Runner? Brain;
        public void Enter(Mind next, float duration = 0)
        {
            State = next;
            Delay = duration;
            Anim.CrossFade(next switch {
                Mind.Chase or Mind.Return => "Walk", Mind.Windup => "Cleave",
                Mind.Broken => "Evade", _ => "Idle"
            }, .06f);
        }
    }

    private readonly Guard[] guards = new Guard[3];
    private Guard? locked;
    private bool lockTest;
    private string slot = "";
    private SaveDocument checkpoint = null!;
    private Animator hero = null!;
    private Transform body = null!, camera = null!, guide = null!;
    private UIText objective = null!, vitals = null!, threat = null!;
    private IDisposable? subscription;
    private MontageHandle strike;
    private Vector3 feet, dashDir, facing = new(0,0,1);
    private float yaw, pitch = .28f, invulnerable, dash, cooldown, skill, flash, time, chainTime;
    private PlayerControls controls = null!;
    private IDisposable? menu;
    private bool listening;
    private string? actionTest;
    private int actionFrame;
    private IDisposable? directorTest;
    private int step, hp, mana, potions, kills, weapon, chain, hits;
    private bool replay, retrySave, walking, ready, restoreTest;
    private readonly Transform[] sparks = new Transform[8];
    private Vector3 impact;
    private SoundBank? combatAudio;
    private ParticleEffect hitEffect = null!;
    private readonly GameplayEvents events = new();
    private ulong eventSequence;
    private bool useTree, logDecisions;
    private string? lastDecision;
    private bool visibleSparks;
    private int checkpointKills;
    private bool heavy;
    private bool portrait, survivalTest, revived;
    private float saveRetry;
    private string hint = "";
    private float hintLife;

    private static T Find<T>(string name) where T : class, IEntityComponent =>
        World.Find(name)!.GetComponent<T>();
    private static Vector3 Flat(Vector3 v) => new(v.X,0,v.Z);
    private static float Range(Vector3 a, Vector3 b) => Flat(a-b).Length;
    private static Vector3 Forward(float a) => new(MathF.Sin(a),0,MathF.Cos(a));
    private static void Turn(Transform t, Vector3 dir) => t.RotationEuler = new(0, MathF.Atan2(dir.X,dir.Z),0);
    private static bool Clear(Vector3 a, Vector3 b)
    {
        var d = b-a;
        return MathF.Abs(d.Y) < 1.6f && (d.Length < .02f ||
            Physics3D.Raycast(a+Vector3.up, d.Normalized, d.Length, 2) == null);
    }

    private void OnEnable()
    {
        controls = new PlayerControls(Entity);
        string? mode = Application.GetTestArgument("ember");
        useTree = mode is "ai" || mode == null;
        logDecisions = mode == "ai";
        lastDecision = null;
        var tree = BehaviorTree.Load(840000000000000052UL);
        try { combatAudio=new SoundBank(Entity,840000000000000056UL); }
        catch (Exception ex) { Log.Info("[Ember] audio unavailable "+ex.Message); }
        hitEffect = ParticleEffect.Load(840000000000000053UL);
        actionTest = mode is "bind" or "rebind" ? mode : null;
        portrait = mode == "encounter";
        survivalTest = mode == "survival";
        lockTest = mode == "lock";
        replay = mode is "ai" or "test" || portrait || survivalTest || lockTest;
        restoreTest = mode == "restore";
        slot = replay || restoreTest ? "EmberPassQA" : "EmberPassStory";
        if (replay) SaveData.Delete(slot);
        checkpoint = SaveData.ReadDocument(slot) ?? new SaveDocument();
        retrySave = heavy = revived = false;
        camera = GetComponent<Transform>();
        body = Find<Transform>("Ranger");
        hero = Find<Animator>("Ranger");
        guide = Find<Transform>("Guide");
        objective = Find<UIText>("Objective");
        vitals = Find<UIText>("Vitals");
        threat = Find<UIText>("Threat");
        for (int i=0;i<3;++i)
            guards[i] = new Guard { Body=Find<Transform>("Warden"+i), Anim=Find<Animator3D>("Warden"+i), Index=i };
        foreach (var guard in guards)
        {
            guard.Bar=Find<Transform>("Health"+guard.Index);
            guard.Back=Find<Transform>("Back"+guard.Index);
            guard.Fill=guard.Bar.Entity.GetComponent<MeshRenderer>();
            if (useTree && guard.Index==0) guard.Brain=new BehaviorTree.Runner(tree);
            guard.Body.Entity.ActiveSelf=false;
            guard.Bar.Entity.ActiveSelf=false;
            guard.Back.Entity.ActiveSelf=false;
            guard.Fill.CastShadows=false;
            guard.Back.Entity.GetComponent<MeshRenderer>().CastShadows=false;
        }
        for (int i=0;i<sparks.Length;++i)
        {
            sparks[i]=Find<Transform>("Spark"+i);
            var mesh=sparks[i].Entity.GetComponent<MeshRenderer>();
            mesh.Emission=new Color(.12f,.88f,1);
            mesh.EmissionIntensity=4;
            mesh.CastShadows=false;
        }
        subscription = hero.SubscribeMontage(Notify);
        step = kills = weapon = 0;
        potions = 3;
        if (checkpoint.TryGetString(QuestKey, out string save))
        {
            var a = save.Split(',');
            if (a.Length is not (4 or 5) || !int.TryParse(a[0],out step) || !int.TryParse(a[1],out kills)
                || !int.TryParse(a[2],out weapon) || !int.TryParse(a[3],out potions)
                || step<0 || step>Route.Length || kills<0 || kills>20 || weapon<0 || weapon>2 || potions<0 || potions>5)
                throw new InvalidOperationException("Invalid Ember Pass checkpoint");
            heavy=a.Length==5 && a[4]=="1";
            Log.Info($"[Ember] restored step={step} kills={kills}");
        }
        if (Application.HasTestArgument("audit"))
            foreach (var c in ComponentSchema.GetComponents())
                foreach (var p in c.Properties)
                    Log.Info($"[Schema] {c.TypeId}|{c.StableName}|{c.SchemaVersion}|{c.IsInspectorVisible}|{p.PropertyId}|{p.StableName}|{p.Kind}|{p.IsAssetReference}");
        ResetHero();
        guide.Entity.GetComponent<MeshRenderer>().Enabled=false;
        Find<MeshRenderer>("Signal").Enabled=false;
        ready = false;
    }

    private int MaxHP => 130 + (kills/2)*15;
    private void ResetHero()
    {
        strike.Stop(0);
        strike = default;
        hp = MaxHP;
        energy = 100;
        mana = 0;
        invulnerable = 1;
        walking = false;
        flash = hintLife = 0;
        facing = new(0,0,1);
        hero.CrossFade("Idle",.05f);
        dash = cooldown = skill = chainTime = time = 0;
        chain = 0;
        feet = Route[Math.Max(0,step-1)];
        yaw = 0;
        body.Position = feet;
        camera.Position = feet + new Vector3(0,3,-5);
    }

    private void Save()
    {
        checkpoint.Set(QuestKey,$"{step},{kills},{weapon},{potions},{(heavy?1:0)}");
        retrySave = !FlushCheckpoint();
        saveRetry=2;
    }

    private bool FlushCheckpoint()
    {
        try { SaveData.Write(slot, checkpoint); return true; }
        catch (Exception ex)
        {
            Log.Info($"[Ember] checkpoint write failed: {ex.Message}");
            return false;
        }
    }

    private void Encounter()
    {
        locked=null;
        checkpointKills=kills;
        Find<MeshRenderer>("Gate").Enabled = step < 3;
        Find<MeshRenderer>("Battery").Enabled = step < 4;
        var flame = Find<MeshRenderer>("Signal");
        flame.Enabled = step >= 7;
        flame.Emission = new Color(.1f,.8f,1);
        flame.EmissionIntensity = 5;
        guide.Entity.GetComponent<MeshRenderer>().Enabled = step < Route.Length;
        int number = step switch { 1=>1, 2=>2, 3=>1, 5=>3, 6=>1, _=>0 };
        foreach (var g in guards)
        {
            g.Senses.Clear();
            g.Brain?.Stop();
            g.Body.Entity.ActiveSelf = g.Index < number;
            if (g.Index >= number) { g.State=Mind.Dead; continue; }
            g.Elite = step is 3 or 6;
            g.Enraged=false;
            g.Max=g.HP = g.Elite ? 245 : 78;
            g.Armor = g.Elite ? 5 : 2;
            var p = Route[step]+new Vector3((g.Index-(number-1)*.5f)*2.8f,0,-1.4f);
            g.Home = Ground(p+Vector3.up*1.5f,4)?.Point ?? p;
            g.Body.Position = g.Home;
            float scale = g.Elite ? 1.38f : 1;
            g.Body.Scale = new(scale,scale,scale);
            g.Blocked = 0;
            g.Enter(Mind.Watch);
        }
    }

    private void Message(string text) { hint=text; hintLife=1.1f; }
    private void Notify(MontageEvent e)
    {
        if (hp<=0 || e.Instance!=strike.Id || e.Kind!=MontageEventKind.Point || e.Key!="Hit" || dash>0) return;
        var move = Moves[(int)e.SectionId-1];
        foreach (var g in guards)
        {
            if (g.State==Mind.Dead) continue;
            var p=g.Body.Position;
            if (Range(feet,p)>move.Reach || !Clear(feet,p) || (e.SectionId<7 && Vector3.Dot(Flat(p-feet).Normalized,facing)<.08f)) continue;
            int power = move.Damage + weapon*6 + kills/2;
            if (heavy) power=power*5/4;
            if (e.SectionId==7) power*=2;
            impact=p+Vector3.up*1.23f;
            var hit = new GameplayEvent(Time.FixedFrameCount,body.Entity.Id,body.Entity.RuntimeGeneration,
                ++eventSequence,"Hit",impact,8);
            if (events.Publish(hit))
            {
                bool gpu=!Application.HasTestArgument("cpu-effects") && hitEffect.TrySpawnGpu(Entity,hit);
                if (!gpu) { hitEffect.Burst(hit); visibleSparks=true; }
                if (eventSequence==1) Log.Info($"[Ember] GPU particles={gpu}");
                ulong voice=combatAudio?.Play(hit) ?? 0;
                if (eventSequence==1) Log.Info($"[Ember] audio bank={combatAudio!=null} voice={voice}");
                foreach (var witness in guards)
                    if (witness.Brain!=null && !witness.Elite && witness.State!=Mind.Dead)
                        witness.Senses.Observe(body.Entity.Id,body.Entity.RuntimeGeneration,witness.Body.Position,
                            witness==g ? feet : p,witness==g ? Sense.Damage : Sense.Noise,hit.Radius,time,2);
            }
            bool broken=g.State==Mind.Broken;
            int damage=broken ? power*2 : g.Armor>0 ? power*2/3 : power;
            g.HP-=damage;
            hits++;
            flash=.11f;
            mana=Math.Min(100,mana+(heavy?8:12));
            if (g.HP<=0)
            {
                g.State=Mind.Dead;
                g.Brain?.Stop();
                g.Body.Entity.ActiveSelf=false;
                kills++;
                Message(g.Elite ? "SENTINEL FALLEN    + 1 shard" : "Warden defeated    + 1 shard");
                Log.Info($"[Ember] defeated {kills} section={e.SectionId}");
            }
            else if (!broken && (g.Armor-=e.SectionId>=7 ? 3 : 1)<=0)
            {
                g.Enter(Mind.Broken,1.85f);
                Message($"ARMOR BREAK    -{damage}");
            }
            else Message($"{move.Name}    -{damage}");
        }
    }

    private static RaycastHit3D? Ground(Vector3 origin, float distance)
    {
        var hit = Physics3D.Raycast(origin,Vector3.down,distance,1);
        if (hit != null) return hit;
        // On a shared triangle edge the center ray can miss by a float rounding error.
        // Sample just beside it, keeping the walker on its original horizontal path.
        var side = Physics3D.Raycast(origin+new Vector3(.002f,0,.002f),Vector3.down,distance,1);
        if (side is not {} sample) return null;
        return sample with { Point = new Vector3(origin.X,sample.Point.Y,origin.Z) };
    }

    private Vector3 Walk(Vector3 from, Vector3 direction, float distance)
    {
        // Sweep in small increments so dashes cannot cross the gate or a thin wall.
        for (;distance>.00001f;distance-=.13f)
        {
            var p=from+direction*MathF.Min(.13f,distance);
            if (step<3 && p.Z>267.4f && p.Z<284 && p.X>259.6f && p.X<268.4f) break;
            var ground=Ground(p+Vector3.up*.65f,1.35f);
            if (ground==null || ground.Value.Normal.Y<.65f || Physics3D.CheckSphere(ground.Value.Point+Vector3.up*.85f,.38f,2)) break;
            from=ground.Value.Point;
        }
        return from;
    }

    private void Think(Guard g,float dt)
    {
        var p=g.Body.Position;
        float d=Range(feet,p);
        g.Delay-=dt;
        if (g.Elite && !g.Enraged && g.HP<g.Max/2 && g.State!=Mind.Broken)
        {
            g.Enraged=true;
            g.Armor=3;
            g.Enter(Mind.Recover,.4f);
            Message("ENRAGED    Double strike damage");
        }
        if (g.State==Mind.Windup)
        {
            if (g.Delay>0) return;
            if (hp>0 && d<2.45f && invulnerable<=0 && Clear(p,feet) && Vector3.Dot(g.Facing,Flat(feet-p).Normalized)>.35f)
            {
                hp=Math.Max(0,hp-(g.Enraged?62:g.Elite?31:16));
                flash=.19f;
                invulnerable=.45f;
                Message("Hit!   Evade during the windup");
                if (hp==0) { strike.Stop(0); strike=default; }
            }
            g.Enter(Mind.Recover,g.Elite?.62f:1.1f);
            return;
        }
        if (g.State is Mind.Broken or Mind.Recover)
        {
            if (g.Delay>0) return;
            if (g.State==Mind.Broken) g.Armor=g.Elite?5:2;
            g.Enter(Mind.Chase);
        }
        var destination=feet;
        bool attack=false;
        if (g.Brain is { } brain && !g.Elite)
        {
            bool visible=d<=Sight && Clear(p,feet);
            g.Senses.Observe(body.Entity.Id,body.Entity.RuntimeGeneration,p,feet,Sense.Sight,Sight,time,2,visible);
            var known=g.Senses.Best(time);
            if (known.HasValue) destination=known.Value.Position;
            brain.Blackboard["Leash"]=Range(g.Home,p)>16 || g.Blocked>1.8f;
            brain.Blackboard["Visible"]=visible;
            brain.Blackboard["Remembered"]=known.HasValue;
            brain.Blackboard["WithinReach"]=visible && d<1.84f;
            brain.Blackboard["Away"]=Range(g.Home,p)>.3f;
            var task=brain.Tick();
            if (logDecisions && task!=lastDecision)
            {
                Log.Info($"[Ember] guard={g.Index} task={task} visible={visible} sense={known?.Sense}");
                lastDecision=task;
            }
            if (task=="Watch")
            {
                if (g.State!=Mind.Watch) g.Enter(Mind.Watch);
                return;
            }
            attack=task=="Attack";
            var nextMind=task=="Return" ? Mind.Return : Mind.Chase;
            if (nextMind!=g.State) { g.Blocked=0; g.Enter(nextMind); }
            if (task=="Investigate" && Range(destination,p)<.1f) return;
        }
        else
        {
            if (g.State==Mind.Watch)
            {
                if (d>Sight || !Clear(p,feet)) return;
                g.Enter(Mind.Chase);
            }
            if (g.State!=Mind.Return && (Range(g.Home,p)>16 || d>Sight*1.6f || g.Blocked>1.8f))
            {
                g.Enter(Mind.Return);
                g.Blocked=0;
            }
            attack=g.State==Mind.Chase && d<1.84f && Clear(p,feet);
        }
        if (g.State==Mind.Return && (Range(p,g.Home)<.3f || g.Blocked>2))
        {
            g.Body.Position=g.Home;
            g.Blocked=0;
            g.Enter(Mind.Watch);
            return;
        }
        var aim=Flat(feet-p).Normalized;
        if (attack)
        {
            g.Facing=aim;
            Turn(g.Body,aim);
            g.Enter(Mind.Windup,g.Elite?.42f:.55f);
            return;
        }
        if (g.State==Mind.Return) destination=g.Home;
        var velocity=Flat(destination-p).Normalized;
        foreach (var other in guards)
        {
            if (other==g || other.State==Mind.Dead) continue;
            var away=Flat(p-other.Body.Position);
            if (away.Length<1.3f) velocity+=away.Normalized*(1.3f-away.Length);
        }
        velocity=velocity.Normalized;
        var next=Walk(p,velocity,dt*Chase*(g.Enraged?1.65f:g.Elite?1.18f:1));
        g.Blocked=Range(p,next)<.001f ? g.Blocked+dt : 0;
        g.Body.Position=next;
        Turn(g.Body,velocity);
    }

    private bool Attack(int index, Guard? opponent)
    {
        if (strike.IsPlaying || dash>0 || hp<=0) return false;
        if (opponent!=null && Range(feet,opponent.Body.Position)<6)
        {
            facing=Flat(opponent.Body.Position-feet).Normalized;
            Turn(body,facing);
        }
        if (!hero.TryPlayMontage(Blade,out strike,Moves[index].Name,10))
        {
            Message("Blade unavailable");
            if (replay) throw new InvalidOperationException("Blade montage failed");
            return false;
        }
        if (index==6) skill=3;
        if (index==7) mana=0;
        chain=index<5 ? (index+1)%5 : 0;
        chainTime=1.15f;
        return true;
    }

    private float energy=100;
    private bool CanLock(Guard g) => g.State!=Mind.Dead && Range(feet,g.Body.Position)<=14
        && Clear(feet,g.Body.Position);

    private Guard? SelectTarget(Guard? previous)
    {
        Guard? best=null;
        for (int i=0;i<guards.Length;++i)
        {
            var g=guards[previous==null ? i : (previous.Index+i+1)%guards.Length];
            if (!CanLock(g)) continue;
            if (previous!=null) return g;
            if (best==null || Range(feet,g.Body.Position)<Range(feet,best.Body.Position)) best=g;
        }
        return best;
    }

    private void UpdateLock(float dt, bool toggle, bool cycle)
    {
        if (locked!=null && !CanLock(locked)) locked=null;
        if (toggle) locked=locked==null ? SelectTarget(null) : null;
        else if (cycle) locked=SelectTarget(locked);
        if (locked==null) return;
        var delta=Flat(locked.Body.Position-feet);
        if (delta.Length<.01f) return;
        float turn=MathF.Atan2(delta.X,delta.Z)-yaw;
        yaw+=MathF.Atan2(MathF.Sin(turn),MathF.Cos(turn))*(1-MathF.Exp(-10*dt));
        if (dash<=0 && !strike.IsPlaying) { facing=delta.Normalized; Turn(body,facing); }
    }

    private void Control(float dt, Guard? opponent, Vector3 target)
    {
        if (controls.Gameplay.Tide.WasPressedThisFrame()) { heavy=false; Message("Tide    +focus and movement"); }
        if (controls.Gameplay.Forge.WasPressedThisFrame()) { heavy=true; Message("Forge    +25% damage"); }
        var look=controls.Gameplay.Look.ReadValue();
        var orbit=controls.Gameplay.Orbit.ReadValue();
        if (!replay)
        {
            if (locked==null) yaw+=look.X*.006f+dt*2*(controls.Gameplay.Turn.ReadAxis()+orbit.X);
            pitch=Math.Clamp(pitch+look.Y*.004f-orbit.Y*dt,-.08f,.92f);
        }
        var move=controls.Gameplay.Move.ReadValue();
        float x=move.X, z=move.Y;
        var dir=(Forward(yaw)*z+Forward(yaw+1.570796f)*x).Normalized;
        float range=opponent==null?999:Range(feet,opponent.Body.Position);
        var attack=controls.Gameplay.Attack;
        bool hit=attack.TryPeekBuffered(.25,out var pending);
        bool special=controls.Gameplay.Skill.WasPressedThisFrame(), finish=controls.Gameplay.Finish.WasPressedThisFrame();
        if (replay)
        {
            var p=opponent?.Body.Position??target;
            dir=Range(feet,p)>(opponent==null?.2f:1.5f) ? Flat(p-feet).Normalized : new Vector3();
            if (step==3 && feet.Z<267 && feet.X<262) dir=Flat(Route[2]-feet).Normalized;
            hit=!survivalTest && range<2.35f;
            finish=hit && mana>=100;
            special=hit && skill<=0 && step>=3;
            if(dir.Length>.1f) yaw=MathF.Atan2(dir.X,dir.Z);
        }
        if (controls.Gameplay.Potion.WasPressedThisFrame() && potions>0 && hp<MaxHP)
        {
            --potions;
            hp=Math.Min(MaxHP,hp+70);
            Message("Tonic    +70 HP");
        }
        if (controls.Gameplay.Dodge.WasPressedThisFrame() && energy>=30 && cooldown<=0)
        {
            strike.Stop(0);
            strike=default;
            dashDir=dir.Length>.1f?dir:facing;
            dash=.22f;
            invulnerable=.29f;
            cooldown=.68f;
            energy-=30;
            attack.Clear();
            Turn(body,dashDir);
            hero.CrossFade("Evade",.05f);
        }
        if (dash>0)
        {
            feet=Walk(feet,dashDir,MathF.Min(dash,dt)*14);
            dash-=dt;
            if (dash<=0) hero.CrossFade(walking?"Walk":"Idle",.08f);
            return;
        }
        if (finish && mana>=100) Attack(7,opponent);
        else if (special && skill<=0) Attack(6,opponent);
        else if (hit)
        {
            if (strike.IsPlaying && chainTime>0 && chain>0 &&
                strike.TryQueueNext(Moves[chain-1].Name,Moves[chain].Name,"Chain"))
            {
                if (!replay) attack.Confirm(pending.Sequence);
                chain=(chain+1)%5;
                chainTime=1.6f;
            }
            else if (!strike.IsPlaying && Attack(cooldown>.27f?5:chainTime>0?chain:0,opponent) && !replay)
                attack.Confirm(pending.Sequence);
        }
        bool moving=dir.Length>.1f;
        if (moving)
        {
            if (locked==null && !strike.IsPlaying) { facing=dir; Turn(body,dir); }
            feet=Walk(feet,dir,dt*(strike.IsPlaying?1.55f:heavy?5.45f:6.8f));
        }
        if (moving!=walking && !strike.IsPlaying)
        {
            hero.CrossFade(moving?"Walk":"Idle",.15f);
            walking=moving;
        }
    }

    private void Draw(Vector3 target, Guard? enemy)
    {
        body.Position=feet;
        var pivot=feet+Vector3.up*1.42f;
        float tilt=feet.Y<18?.13f:pitch;
        var eye=Vector3.up*MathF.Sin(tilt)-Forward(yaw)*MathF.Cos(tilt);
        float length=feet.Y<18?3.4f:5.9f;
        var wall=Physics3D.Raycast(pivot,eye,length,3);
        if (wall!=null) length=Math.Clamp((wall.Value.Point-pivot).Length-.18f,.8f,length);
        camera.Position=pivot+eye*length+Vector3.up*(MathF.Max(0,flash)*.32f*MathF.Sin(time*100));
        camera.RotationEuler=new(tilt,yaw,0);
        guide.Position=target+Vector3.up*(2.4f+.16f*MathF.Sin(time*3));
        var right=Forward(yaw+1.570796f);
        foreach (var g in guards)
        {
            bool show=g.State!=Mind.Dead;
            if (g.Bar.Entity.ActiveSelf!=show)
            {
                g.Bar.Entity.ActiveSelf=show;
                g.Back.Entity.ActiveSelf=show;
            }
            if (!show) continue;
            var at=g.Body.Position+Vector3.up*(g.Elite?3.2f:2.33f);
            float fraction=(float)g.HP/g.Max;
            g.Bar.Scale=new(1.21f*fraction,g==locked?.13f:.067f,.035f);
            g.Bar.Position=at+eye*.054f-right*(.605f*(1-fraction));
            g.Back.Position=at;
            g.Bar.RotationEuler=g.Back.RotationEuler=camera.RotationEuler;
            g.Fill.Color=g.State switch {
                Mind.Windup => new Color(1,.15f,.09f), Mind.Broken=>new Color(.15f,1,.93f),
                _=> new Color(1,.68f,.16f) };
        }
        if (hitEffect.Alive>0)
        {
            for (int i=0;i<Math.Min(hitEffect.Alive,sparks.Length);i++)
            {
                sparks[i].Position=hitEffect.Position(i);
                sparks[i].RotationEuler=new(time*4,i*.7854f,0);
            }
        }
        string info=enemy==null ? "Area clear    /    Follow the amber light" :
            $"{(enemy.Elite?"SENTINEL":"WARDEN")}    HP {enemy.HP}    GUARD {Math.Max(0,enemy.Armor)}    {enemy.State}";
        threat.Text=(locked==null ? "" : "[LOCK]  ")+(hintLife>0 ? hint : info);
        vitals.Text=$"LV {1+kills/2}     HP {hp}/{MaxHP}     STAMINA {(int)energy}     FOCUS {mana}     {(heavy?"FORGE":"TIDE")} +{weapon}     H   TONIC x{potions}";
        string prompt=enemy==null && Range(feet,target)<1.65f ? "[ E ]  Interact" : $"{Range(feet,target):F0} m";
        objective.Text=retrySave ? "Save failed    /    retrying" : step==Route.Length ?
            "DAWN RESTORED    /    Expedition complete    /    N   New journey" :
            $"EMBER PASS      {step+1} / 8      {Goals[step]}       {prompt}";
        if (hp<=0) objective.Text="FALLEN     /     R    Revive at the last checkpoint";
    }

    // Used by Verify.py on a fresh QA project with its own generated action handle.
    private void VerifyActions()
    {
        var attack = controls.Gameplay.Attack;
        bool restart = actionTest == "rebind";
        var defaultKey=Application.GetTestArgument("attack-key")=="K" ? KeyCode.K : KeyCode.J;
        switch (actionFrame++)
        {
            case 0:
                Input.SimulateMousePosition(new Vector2(4,4));
                Input.SimulateKeyTap(restart ? KeyCode.L : defaultKey);
                break;
            case 1:
                if (!attack.WasPressedThisFrame() || !attack.TryPeekBuffered(.25,out var hit)
                    || !attack.Confirm(hit.Sequence) || attack.Confirm(hit.Sequence))
                    throw new InvalidOperationException("Action missing or consumed twice");
                if (!controls.RebindKey(1050,restart ? defaultKey : KeyCode.L))
                    throw new InvalidOperationException("Override was not persisted");
                Input.SimulateKeyTap(restart ? KeyCode.L : defaultKey);
                break;
            case 2:
                if (attack.WasPressedThisFrame()) throw new InvalidOperationException("Old key still active");
                Input.SimulateMouseClick(new Vector2(4,4));
                Input.SimulateKeyTap(restart ? defaultKey : KeyCode.L);
                break;
            case 3:
                if (!attack.WasPressedThisFrame() || !attack.Confirm(attack.Sample.Sequence))
                    throw new InvalidOperationException("Combined attack missing");
                break;
            case 4:
                if (attack.Sample.Sequence!=0) throw new InvalidOperationException("Duplicate attack");
                directorTest=controls.PushContext(controls.Cinematic.MapId);
                menu=controls.PushContext(controls.UI.MapId);
                break;
            case 5:
                Input.SimulateKey(restart ? defaultKey : KeyCode.L,true);
                Input.SimulateKeyTap(KeyCode.Enter);
                break;
            case 6:
                if (!controls.UI.Submit.WasPressedThisFrame() || attack.Sample.Sequence!=0)
                    throw new InvalidOperationException("Menu input leaked");
                menu!.Dispose();
                menu=null;
                if (controls.ActiveMap!=controls.Cinematic.MapId)
                    throw new InvalidOperationException("Nested director lost ownership");
                break;
            case 7:
                directorTest!.Dispose();
                break;
            case 8:
                if (attack.WasPressedThisFrame() || attack.Sample.Sequence!=0)
                    throw new InvalidOperationException("Held key triggered after menu");
                Input.ReleaseSimulatedKeys();
                Log.Info("[Ember] actions verified "+actionTest+" default="+defaultKey);
                Application.Quit(0);
                break;
        }
    }

    private void FixedUpdate()
    {
        hitEffect.Advance(Time.FixedFrameCount,Time.FixedDeltaTime);
    }

    private void Update()
    {
        if (!replay)
        {
            controls.Update();
            if (actionTest != null && Application.HasTestArgument("input-qa")) { VerifyActions(); return; }
            if (menu == null && controls.Gameplay.Menu.WasPressedThisFrame())
            {
                menu=controls.PushContext(controls.UI.MapId);
                threat.Text="Paused    Enter / Esc resume    F2 change attack key";
                return;
            }
            if (menu != null)
            {
                if (controls.UI.Cancel.WasPressedThisFrame() || controls.UI.Submit.WasPressedThisFrame())
                {
                    menu.Dispose();
                    menu=null;
                    listening=false;
                }
                else if (controls.UI.Remap.WasPressedThisFrame())
                {
                    listening=true;
                    threat.Text="Press A-Z to bind attack    Esc cancels";
                }
                else if (listening)
                {
                    for (int code=65; code<=90; code++)
                        if (Input.WasKeyPressed((KeyCode)code))
                        {
                            listening=false;
                            threat.Text=controls.RebindKey(1050,(KeyCode)code)
                                ? $"Attack bound to {(char)code}    Enter resume"
                                : "Key conflict or save failed    F2 retry";
                            break;
                        }
                }
                return;
            }
        }
        float dt=Math.Min(.0667f,Time.DeltaTime);
        if (Ground(feet+Vector3.up,2)==null)
        {
            objective.Text="Loading the pass...";
            return;
        }
        if (!ready)
        {
            ready=true;
            Encounter();
            if (restoreTest)
            {
                // Test the cooked collider, including the outer tiles formerly covered by Meadow boxes.
                var terrain = World.Find("Pass")!;
                for (int z=-3; z<=3; ++z)
                for (int x=-3; x<=3; ++x)
                {
                    var hit = Physics3D.Raycast(new Vector3(x*256+128,200,z*256+128),Vector3.down,220,1);
                    if (hit == null || hit.Value.Entity.Id != terrain.Id)
                    {
                        Log.Info($"[Ember] missing terrain collision at {x}/{z}");
                        Application.Quit(6);
                        return;
                    }
                }
                Log.Info($"[Ember] terrain tiles=49 collider={terrain.Id}");
                Log.Info($"[Ember] restore check {step} / {kills}");
                Application.Quit(step==8 && kills==8 ? 0:3);
                return;
            }
        }
        time+=dt;
        if (retrySave)
        {
            if ((saveRetry-=dt)>0) return;
            saveRetry=2;
            retrySave=!FlushCheckpoint();
            if (retrySave) { objective.Text="Saving checkpoint failed. Retrying..."; return; }
            if (step==8 && replay) Application.Quit(kills==8 && hits>8 ? 0:4);
        }
        if (visibleSparks && hitEffect.Alive==0)
        {
            visibleSparks=false;
            foreach (var s in sparks) s.Position=new(0,-20,0);
        }
        if (hp<=0)
        {
            if (controls.Gameplay.Respawn.WasPressedThisFrame() || survivalTest)
            {
                kills=checkpointKills;
                if (survivalTest)
                {
                    revived=true;
                    Log.Info($"[Ember] respawn step={step} kills={kills}");
                }
                ResetHero();
                Encounter();
            }
            return;
        }
        if (step==8 && controls.Gameplay.Restart.WasPressedThisFrame())
        {
            step=kills=weapon=0;
            potions=3;
            ResetHero(); Encounter(); Save();
        }
        invulnerable-=dt; cooldown-=dt; skill-=dt; flash-=dt;
        chainTime-=dt; hintLife-=dt;
        energy=Math.Min(100,energy+dt*23);
        var target=Route[Math.Min(step,Route.Length-1)];
        Guard? nearest=null;
        if (survivalTest && revived)
        {
            Log.Info($"[Ember] revived hp={hp} step={step}");
            Application.Quit(hp==MaxHP && step==1 && kills==0 ? 0:7);
            return;
        }
        foreach (var g in guards)
        {
            if (g.State==Mind.Dead) continue;
            if (!portrait || Range(feet,g.Body.Position)>3.4f) Think(g,dt);
            if (nearest==null || Range(feet,g.Body.Position)<Range(feet,nearest.Body.Position)) nearest=g;
            if (hp<=0) break;
        }
        if (lockTest && step==2 && CanLock(guards[0]) && CanLock(guards[1]))
        {
            UpdateLock(dt,true,false);
            var first=locked;
            UpdateLock(dt,false,true);
            bool switched=first!=null && locked!=null && locked!=first;
            UpdateLock(dt,true,false);
            if (switched && locked==null) Log.Info("[Ember] lock switch release OK");
            Application.Quit(switched && locked==null ? 0 : 8);
            return;
        }
        if (!replay && hp>0)
        {
            UpdateLock(dt,controls.Gameplay.Lock.WasPressedThisFrame(),controls.Gameplay.CycleTarget.WasPressedThisFrame());
            nearest=locked??nearest;
        }
        bool pose = portrait && nearest!=null && Range(feet,nearest.Body.Position)<=3.4f;
        if (hp>0 && !pose && !(survivalTest && step==1 && nearest!=null && Range(feet,nearest.Body.Position)<2))
            Control(dt,nearest,target);
        if (pose)
        {
            yaw=MathF.Atan2(nearest!.Body.Position.X-feet.X,nearest.Body.Position.Z-feet.Z)-.28f;
            Turn(body,nearest.Body.Position-feet);
        }
        Draw(target,nearest);
        if (hp<=0 && replay && !survivalTest) { Application.Quit(5); return; }
        if (step==8 || hp<=0 || nearest!=null || Range(feet,target)>(replay?.22f:1.65f)
            || MathF.Abs(feet.Y-target.Y)>1 || (!replay && !controls.Gameplay.Interact.WasPressedThisFrame())) return;
        ++step;
        if (step is 3 or 6)
        {
            ++weapon;
            potions=Math.Min(5,potions+1);
            Message("Blade reforged    +6 damage");
        }
        hp=Math.Min(MaxHP,hp+35);
        Save();
        Log.Info($"[Ember] checkpoint {step} kills={kills} hits={hits} hp={hp}");
        Encounter();
        if (step==8 && replay && !retrySave) Application.Quit(kills==8 && hits>8 ? 0:4);
    }

    private void OnDisable()
    {
        controls?.Dispose();
        menu=null;
        subscription?.Dispose();
        strike.Stop(0);
        if (retrySave) retrySave = !FlushCheckpoint();
    }
}
