using TomCat;
using System.Collections.Generic;

public sealed class WorldRoute : MonoBehaviour
{
    private WorldPartition? grid;
    private int step;
    private float elapsed;
    private bool announced;
    private string? lastError;
    private readonly WorldCell[] route = {
        new(0,0), new(1,0), new(0,0), new(-3,-3), new(3,3), new(0,0)
    };

    private void OnEnable()
    {
        var cells = new List<WorldTile>();
        for (int z = -3; z <= 3; z++)
        for (int x = -3; x <= 3; x++)
            cells.Add(new WorldTile(new WorldCell(x,z),
                new SceneAsset(830000000000000100UL + (ulong)((z+3)*7+x+3))));
        grid = new WorldPartition("LargeWorldRoute", cells, graceSeconds: 0.5f);
        step = 0;
        elapsed = 0;
        announced = false;
        if (grid.GetState(42, out var saved, out var last))
            Log.Info($"[World] restored checkpoint {last} at {saved.X}/{saved.Z}");
    }

    private void Update()
    {
        if (grid == null) return;
        var cell = route[step];
        var eye = new Vector3(cell.X*256+128, 85, cell.Z*256+32);
        grid.Tick(eye, Time.DeltaTime);
        if (grid.Error != null && grid.Error != lastError) {
            Log.Info($"[World] transition error {grid.Error}");
        }
        lastError = grid.Error;
        if (!grid.Ready) return;
        if (!announced) {
            GetComponent<Transform>().Position = eye;
            Log.Info($"[World] arrived {step} at {cell.X}/{cell.Z} loaded={grid.ResidentCount}");
            grid.SetState(42, cell, step.ToString());
            announced = true;
        }
        elapsed += Time.DeltaTime;
        if (elapsed >= 1.5f && step+1 < route.Length) {
            Log.Info($"[World] settled {step} loaded={grid.ResidentCount}");
            elapsed = 0;
            announced = false;
            ++step;
        }
    }
    private void OnDisable() { grid?.Flush(); }
}
