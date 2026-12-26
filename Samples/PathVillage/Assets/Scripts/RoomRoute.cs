using System;
using TomCat;

namespace PathVillage;

// Room floors and doors are instantiated from the same cooked asset, with separate ownership.
internal sealed class RoomRoute(Entity owner) : IRegionStreaming
{
    private readonly SceneInstanceHandle[] handles=new SceneInstanceHandle[3];
    private readonly bool[] opened=new bool[3];
    private bool released;
    private static string Key(int i) => $"nav-room-{i}";

    public bool RequestCell(WorldCell cell)
    {
        int i=cell.X;
        if (i==0) return true;
        if (i<1 || i>2) return false;
        if (!handles[i].IsValid)
        {
            if (i==2 && handles[1].IsValid)
            {
                released=SceneInstances.UnloadInstance(owner,handles[1],false);
                if (!released) return false;
            }
            handles[i]=SceneInstances.InstantiateFromSceneAsset(owner,9738288011634146690UL,
                Key(i),new Vector3(i==1 ? 2 : 10,0,9.5f));
            Log.Info($"[Village] requested {Key(i)} {handles[i]}");
        }
        return handles[i].IsValid;
    }

    public WorldCellSnapshot Snapshot(WorldCell cell)
    {
        int i=cell.X;
        var ready=new WorldCellReadiness(true,true,true,WorldVisualState.Headless);
        if (i==0) return new(cell,1,true,ready);
        var handle=handles[i];
        if (!SceneInstances.IsAlive(owner,handle)) return new(cell,handle.Generation,false,default);
        foreach(var door in DoorController.ActiveDoors)
        {
            if (!door.Entity.IsValid || door.PlacementKey!=Key(i)) continue;
            Vector3 at=door.Entity.GetComponent<Transform>().Position;
            Vector3 pos=owner.GetComponent<Transform>().Position;
            if (!door.IsOpen && door.State==DoorState.Closed &&
                MathF.Abs(at.X-pos.X)<1.5f && MathF.Abs(at.Z-pos.Z)<2)
                door.TryInteract(owner);
            if (!door.IsOpen || door.DoorLeaf==null || door.DoorLeaf.GetComponent<BoxCollider3D>().Enabled) break;
            if (!opened[i]) {
                bool landing=false;
                foreach(var hit in Physics3D.RaycastAll(new Vector3(i==1 ? 2 : 10,1.5f,8.5f),Vector3.down,2,1)) {
                    if (SceneInstances.TryGetOwner(hit.Entity,out string key,out _) && key==Key(i) && hit.Normal.Y>.7f)
                        landing=true;
                }
                if (!landing) break;
                Log.Info($"[Village] open and collision ready {Key(i)}");
            }
            opened[i]=true;
            return new(cell,handle.Generation,true,ready);
        }
        return new(cell,handle.Generation,true,default);
    }

    public bool Complete() => opened[1] && opened[2] && released && !SceneInstances.IsAlive(owner,handles[1])
        && SceneInstances.IsAlive(owner,handles[2]);
}
