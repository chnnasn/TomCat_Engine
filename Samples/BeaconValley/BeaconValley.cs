using System;
using System.Collections.Generic;
using TomCat;

public sealed class BeaconValley : MonoBehaviour
{
    private const string TestSlot = "BeaconValleyReplay";
    private const ulong Quest = 101;
    private static readonly WorldCell Vault = new(1, 1);
    // X, expected ground height, Z. The same targets guide the player and the input replay.
    private static readonly Vector3[] Route = {
        new(248,20,240), new(256,18.8f,256), new(264,20,266),
        new(264,14,293), new(264,20,266), new(264,20,250),
        new(246.5f,20,264), new(248,20,240)
    };
    private static readonly string[] Objectives = {
        "Start patrol", "Cross the muddy pass", "Open the vault gate", "Take the battery",
        "Climb the ramp", "Follow the ridge", "Power the beacon", "Return to camp"
    };
    private WorldPartition? grid;
    private SaveDocument? singleSave;
    private string singleSlot = "";
    private Transform ranger = null!, helmet = null!, pack = null!, guide = null!, camera = null!;
    private Transform brim = null!, stripe = null!, leftBoot = null!, rightBoot = null!;
    private Transform leftSleeve = null!, rightSleeve = null!;
    private Animator3D? animation;
    private bool walking;
    private float lastGait;
    private MeshRenderer gate = null!, battery = null!, signal = null!;
    private UIText label = null!;
    private Vector3 feet;
    private int step;
    private bool replay, headless, started, waitingSave, pauseInVault;
    private float elapsed, wait, retry, gait, collisionDelay;
    private bool fullWorld, singleTerrain, touring;
    private int arrivals, soakSeconds;
    private PlacementRule? rule;
    private readonly HashSet<ulong> placements = new();
    private ulong signature;
    private readonly System.Diagnostics.Stopwatch clock = new();
    private string status = "";

    private void OnEnable()
    {
        string? mode = Application.GetTestArgument("beacon");
        replay = mode == "new" || mode == "resume";
        headless = replay && Application.HasTestArgument("no-graphics");
        pauseInVault = replay && Application.HasTestArgument("pause-in-vault");
        if (Application.HasTestArgument("audit"))
        {
            foreach (var c in ComponentSchema.GetComponents())
                foreach (var p in c.Properties)
                    Log.Info($"[Schema] {c.TypeId}|{c.StableName}|{c.SchemaVersion}|{c.IsInspectorVisible}|{p.PropertyId}|{p.StableName}|{p.Kind}|{p.IsAssetReference}");
        }
        if (mode == "new") SaveData.Delete(TestSlot);
        singleTerrain = World.Find("HLOD 0") == null && (Application.HasTestArgument("single-terrain") || World.Find("Helmet") == null);
        fullWorld = singleTerrain || World.Find("HLOD 0") != null;
        touring = fullWorld && Application.HasTestArgument("tour");
        int.TryParse(Application.GetTestArgument("soak"), out soakSeconds);
        arrivals = 0;
        placements.Clear();
        signature = 0;
        rule = touring && Application.HasTestArgument("pcg") ? PlacementRule.Load(840000000000000071UL) : null;
        clock.Restart();
        step = 0;
        if (singleTerrain)
        {
            singleSlot = touring ? "BeaconTour" : replay ? TestSlot : "BeaconSingle";
            singleSave = SaveData.ReadDocument(singleSlot) ?? new SaveDocument();
            if (singleSave.TryGetString($"v{Quest}", out var saved) && int.TryParse(saved, out step) && step >= 1 && step <= Route.Length)
                Log.Info($"[Beacon] restored {step}");
            else
                step = 0;
        }
        else
        {
            var cells = new WorldTile[fullWorld ? 49 : 4];
            for (int i = 0; i < 4; ++i)
                cells[i] = new(new(i % 2, i / 2), new(840000000000000100UL + (ulong)i));
            if (fullWorld)
            {
                int i = 4;
                for (int z = -3; z <= 3; ++z)
                for (int x = -3; x <= 3; ++x)
                {
                    if (x is 0 or 1 && z is 0 or 1) continue;
                    cells[i] = new(new(x,z), new(840000000000000100UL + (ulong)i));
                    ++i;
                }
            }
            grid = new WorldPartition(touring ? "BeaconTour" : replay ? TestSlot :
                fullWorld ? "BeaconWorld" : "BeaconValley", cells, graceSeconds: touring ? .25f : 5);
            if (grid.GetState(Quest, out var cell, out var saved))
            {
                if (!int.TryParse(saved, out step) || step < 1 || step > Route.Length ||
                    grid.CellAt(Route[step - 1]) != cell) throw new InvalidOperationException("Bad beacon checkpoint");
                Log.Info($"[Beacon] restored {step}");
            }
        }
        feet = Route[Math.Max(0, step - 1)];
        started = waitingSave = false;
        elapsed = wait = retry = gait = 0;
        collisionDelay = replay && Application.HasTestArgument("delay-collision") ? 2 : 0;
        status = "";
        camera = GetComponent<Transform>();
        ranger = World.Find("Ranger")!.GetComponent<Transform>();
        if (fullWorld) animation = World.Find("Ranger")!.GetComponent<Animator3D>();
        else
        {
            helmet = World.Find("Helmet")!.GetComponent<Transform>();
            pack = World.Find("Pack")!.GetComponent<Transform>();
            brim = World.Find("Brim")!.GetComponent<Transform>();
            stripe = World.Find("Pack stripe")!.GetComponent<Transform>();
            leftBoot = World.Find("Left boot")!.GetComponent<Transform>();
            rightBoot = World.Find("Right boot")!.GetComponent<Transform>();
            leftSleeve = World.Find("Left sleeve")!.GetComponent<Transform>();
            rightSleeve = World.Find("Right sleeve")!.GetComponent<Transform>();
        }
        guide = World.Find("Guide")!.GetComponent<Transform>();
        gate = World.Find("Gate")!.GetComponent<MeshRenderer>();
        battery = World.Find("Battery")!.GetComponent<MeshRenderer>();
        signal = World.Find("Signal")!.GetComponent<MeshRenderer>();
        label = World.Find("Objective")!.GetComponent<UIText>();
        ApplyQuest();
        SetLabel("Loading pass...");
    }

    private void ApplyQuest()
    {
        gate.Enabled = step < 3;
        battery.Enabled = step < 4;
        signal.Enabled = step >= 7;
        signal.Emission = new Color(.1f, .8f, 1);
        signal.EmissionIntensity = 5;
        guide.Entity.GetComponent<MeshRenderer>().Enabled = step < Route.Length;
    }

    private void SetLabel(string value)
    {
        if (value == status) return;
        label.Text = status = value;
    }

    private static RaycastHit3D? Ground(Vector3 p) =>
        Physics3D.Raycast(p + Vector3.up * .65f, Vector3.down, 1.35f, 1);

    private bool CheckVault()
    {
        var ramp = Physics3D.Raycast(new(264, 24, 276), Vector3.down, 14, 1);
        var floor = Ground(Route[3]);
        bool collision = ramp?.Entity.Name == "Ramp" && floor?.Entity.Name == "Vault";
        bool safe = collision && MathF.Abs(ramp!.Value.Point.Y - 17) < .1f
            && MathF.Abs(floor!.Value.Point.Y - 14) < .1f;
        // The vault uses built-in primitives. This checks enabled geometry, not GPU residency.
        var visual = headless ? WorldVisualState.Headless :
            collision && floor!.Value.Entity.GetComponent<MeshRenderer>().Enabled
            && ramp!.Value.Entity.GetComponent<MeshRenderer>().Enabled ? WorldVisualState.Ready : WorldVisualState.Waiting;
        if (singleTerrain)
            return collision && collisionDelay <= 0 && safe && visual is WorldVisualState.Ready or WorldVisualState.Headless;
        var snapshot = grid!.Snapshot(Vault);
        if (!snapshot.Active) return false;
        grid.ReportReadiness(Vault, snapshot.Generation, new(true, collision && collisionDelay <= 0, safe, visual));
        return grid.Snapshot(Vault).Traversable;
    }

    private void Move(float x, float z, float dt)
    {
        float length = MathF.Sqrt(x*x + z*z);
        if (length < .001f) return;
        float distance = MathF.Min(.32f, 8 * dt) / MathF.Max(1, length);
        var next = feet + new Vector3(x * distance, 0, z * distance);
        float min = fullWorld ? -767 : 1, max = fullWorld ? 1023 : 511;
        if (next.X < min || next.Z < min || next.X > max || next.Z > max) return;
        if (step < 3 && next.Z > 267.4f && next.Z < 284 && next.X > 259.6f && next.X < 268.4f) return;
        var ground = Ground(next);
        if (ground == null || ground.Value.Normal.Y < .65f) return;
        next.Y = ground.Value.Point.Y;
        if (Physics3D.CheckSphere(next + Vector3.up * .85f, .38f, 2)) return;
        gait += MathF.Sqrt(x*x + z*z) * distance * 3;
        if (fullWorld) ranger.RotationEuler = new(0,MathF.Atan2(x,z),0);
        feet = next;
    }

    private void SampleTile(int x, int z, string terrain)
    {
        if (rule == null || arrivals >= 49) return;
        float? Sample(float px, float pz)
        {
            var hit = Physics3D.Raycast(new(px,200,pz),Vector3.down,220,1);
            if (hit == null || hit.Value.Normal.Y < rule.MinNormalY ||
                !hit.Value.Entity.Name.StartsWith(terrain,StringComparison.Ordinal)) return null;
            if (Physics3D.CheckSphere(hit.Value.Point + Vector3.up*.5f,.45f,2)) return null;
            return hit.Value.Point.Y;
        }
        int before = placements.Count;
        foreach (var candidate in rule.Generate(x,z,Sample))
        {
            var p = candidate.Position;
            if (MathF.Floor(p.X/256)!=x || MathF.Floor(p.Z/256)!=z || !placements.Add(candidate.Id))
                throw new InvalidOperationException("Duplicate or out-of-tile PCG placement");
            signature ^= candidate.Id ^ ((ulong)BitConverter.SingleToUInt32Bits(p.Y)<<32) ^ (uint)candidate.Prototype;
        }
        if (before == placements.Count) throw new InvalidOperationException("Empty PCG tile");
        if (arrivals == 48) Log.Info($"[Beacon] PCG tiles=49 accepted={placements.Count} signature={signature:X16}");
    }

    private void Tour(float dt)
    {
        // Snake through rows, including negative coordinates and a long wrap-around jump.
        int index = arrivals % 49, row = index / 7;
        int x = (row % 2 == 0 ? index % 7 : 6 - index % 7) - 3, z = row - 3;
        var dest = new Vector3(256*x+128,200,256*z+128);
        grid?.Tick(dest, dt);
        if (soakSeconds > 0 && clock.Elapsed.TotalSeconds >= soakSeconds)
        {
            Log.Info($"[Beacon] soak complete arrivals={arrivals} seconds={clock.Elapsed.TotalSeconds:F2}");
            Application.Quit(arrivals >= 49 ? 0 : 2);
            return;
        }
        if (grid != null && (!grid.Ready || grid.Error != null)) return;
        var ground = Physics3D.Raycast(dest, Vector3.down, 220, 1);
        bool inner = x is 0 or 1 && z is 0 or 1;
        string expectedName = (singleTerrain || inner) ? "Pass" : "Meadow";
        if (ground == null || !ground.Value.Entity.Name.StartsWith(expectedName, StringComparison.Ordinal)
            || (!inner && MathF.Abs(ground.Value.Point.Y-20) > .1f))
        {
            if (Time.FrameCount % 120 == 0) Log.Info($"[Beacon] missing ground {x}/{z} hit={ground?.Entity.Name} y={ground?.Point.Y}");
            return;
        }
        int resident = grid?.ResidentCount ?? 1;
        feet = ground.Value.Point;
        DrawRanger();
        SetLabel($"BEACON VALLEY   /   {x}, {z}    |    {resident} {(singleTerrain ? "terrain" : "cells")}    |    Lap {arrivals/49+1}");
        wait += dt;
        if (wait < .25f) return;
        wait = 0;
        SampleTile(x,z,expectedName);
        ++arrivals;
        Log.Info($"[Beacon] arrival {x}/{z} resident={resident} frame={Time.FrameCount}");
        if (arrivals == 49 && soakSeconds <= 0) Application.Quit();
    }

    private void Update()
    {
        float dt = Time.DeltaTime;
        elapsed += dt;
        if (touring) { Tour(dt); return; }
        grid?.Tick(feet, dt);
        bool gridReady = grid?.Ready ?? true;
        string? gridError = grid?.Error;
        var focus = grid?.Focus ?? new WorldCell((int)Math.Floor(feet.X / 256.0), (int)Math.Floor(feet.Z / 256.0));
        if (gridReady && collisionDelay > 0)
        {
            collisionDelay -= dt;
            if (collisionDelay <= 0) Log.Info("[Beacon] collision released");
        }
        if (!gridReady || (focus.X is 0 or 1 && focus.Z is 0 or 1 && !CheckVault()) || (!started && Ground(feet) == null))
        {
            SetLabel(gridError ?? "Preparing pass and vault...");
            wait = gridReady || gridError != null ? wait + dt : 0;
            if (wait > 5)
            {
                Log.Info($"[Beacon] blocked {grid?.ResidentCount ?? 1} {gridError}");
                wait = 0;
            }
            return;
        }
        if (!started)
        {
            started = true;
            Log.Info($"[Beacon] ready cells={grid?.ResidentCount ?? 1} gate={gate.Enabled} battery={battery.Enabled} lit={signal.Enabled}");
        }
        if (waitingSave)
        {
            SetLabel("Save failed. Retrying...");
            if (elapsed < retry) return;
            bool flushed = true;
            if (grid != null) flushed = grid.Flush();
            else if (singleSave != null) { try { SaveData.Write(singleSlot, singleSave); } catch { flushed = false; } }
            if (!flushed) { retry = elapsed + 2; return; }
            waitingSave = false;
        }
        var target = Route[Math.Min(step, Route.Length - 1)];
        float dx = target.X - feet.X, dz = target.Z - feet.Z;
        float dist = MathF.Sqrt(dx*dx + dz*dz);
        bool interact = step is 0 or 2 or 3 or 6;
        bool near = dist < (replay ? .18f : 1.6f) && MathF.Abs(feet.Y - target.Y) < 1;
        float x = 0, z = 0;
        bool use = false;
        if (replay)
        {
            if (!near && step < Route.Length && !(pauseInVault && step == 4)) { x = dx; z = dz; }
            use = near;
        }
        else
        {
            x = (Input.GetKey(KeyCode.D) ? 1 : 0) - (Input.GetKey(KeyCode.A) ? 1 : 0);
            z = (Input.GetKey(KeyCode.W) ? 1 : 0) - (Input.GetKey(KeyCode.S) ? 1 : 0);
            use = Input.GetKeyDown(KeyCode.E);
            if (Input.IsGamepadConnected())
            {
                x += Input.GetGamepadAxis(GamepadAxis.LeftX);
                z -= Input.GetGamepadAxis(GamepadAxis.LeftY);
                use |= Input.WasGamepadButtonPressed(GamepadButton.South);
            }
        }
        if (step < Route.Length)
        {
            guide.Position = target + Vector3.up * (2.2f + .18f * MathF.Sin(elapsed * 3));
            string hint = near && interact ? "E / Pad A" : $"{MathF.Round(dist)} m   {(dx > 1 ? "D" : dx < -1 ? "A" : "")}{(dz > 1 ? "W" : dz < -1 ? "S" : "")}";
            SetLabel($"BEACON VALLEY    {step+1}/8    {Objectives[step]}    |    {hint}");
            if (near && (!interact || use))
            {
                ++step;
                ApplyQuest();
                if (grid != null)
                {
                    grid.SetState(Quest, grid.CellAt(target), step.ToString());
                    waitingSave = !grid.Flush();
                }
                else if (singleSave != null)
                {
                    singleSave.Set($"v{Quest}", step.ToString());
                    try { SaveData.Write(singleSlot, singleSave); waitingSave = false; }
                    catch { waitingSave = true; }
                }
                retry = elapsed + 2;
                Log.Info($"[Beacon] checkpoint {step} ground={feet.Y:F2} cell={focus.X}/{focus.Z} time={elapsed:F3} frame={Time.FrameCount}");
            }
        }
        else SetLabel("BEACON ONLINE    /    Patrol complete");
        if (!waitingSave) Move(x, z, dt);
        DrawRanger();
    }

    private void DrawRanger()
    {
        camera.Position = feet + new Vector3(0, 3.1f, -5.8f);
        if (animation != null)
        {
            ranger.Position = feet;
            bool moving = lastGait != gait;
            lastGait = gait;
            if (moving != walking)
            {
                animation.CrossFade(moving ? "Walk" : "Idle", .15f);
                walking = moving;
            }
            return;
        }
        float swing = MathF.Sin(gait) * .17f;
        leftBoot.Position = feet + new Vector3(-.19f, .35f + MathF.Max(swing, 0), swing);
        rightBoot.Position = feet + new Vector3(.19f, .35f + MathF.Max(-swing, 0), -swing);
        leftSleeve.Position = feet + new Vector3(-.4f, 1, -swing);
        rightSleeve.Position = feet + new Vector3(.4f, 1, swing);
        ranger.Position = feet + Vector3.up;
        helmet.Position = feet + Vector3.up * 1.65f;
        brim.Position = feet + Vector3.up * 1.7f;
        pack.Position = feet + new Vector3(0, 1, -.35f);
        stripe.Position = feet + new Vector3(0, 1, -.5f);
    }

    private void OnDisable() { grid?.Flush(); }
}
