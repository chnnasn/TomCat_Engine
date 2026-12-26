using System;
using System.Collections.Generic;
using TomCat;

namespace PathVillage;

public enum DoorState
{
    Locked = 0,
    Closed = 1,
    Opening = 2,
    Open = 3,
    Closing = 4
}

/// <summary>
/// Full I1 interactive sliding door controller for PathVillage.
/// Drives real DoorLeaf local transform motion, collider pass-through, one-shot open events,
/// obstacle clearance on close, optional DoorConfig SO loading, and SceneInstance state restore.
/// </summary>
public sealed class DoorController : MonoBehaviour
{
    private static readonly List<DoorController> s_ActiveDoors = new();

    public float OpenSpeed = 2.5f;
    public float SlideDistance = 1.6f;
    public float InteractionRange = 2.8f;
    public bool Locked = false;
    public long OptionalConfigAssetHandle = 0;
    public string PlacementKey = string.Empty;

    [SceneReference]
    public Entity? DoorLeaf;

    [SceneReference]
    public Entity? TriggerPlayer;

    public DoorState State { get; private set; } = DoorState.Closed;
    public bool IsOpen => State == DoorState.Open;
    public int OpenEventCount { get; private set; }
    public float OpenProgress { get; private set; }
    public string PromptText => State switch
    {
        DoorState.Locked => "Locked (Press L to Unlock)",
        DoorState.Open or DoorState.Opening => "Press E to Close",
        _ => "Press E to Open"
    };

    private Vector3 m_ClosedLocalPos = Vector3.Zero;
    private bool m_HasClosedPose;
    private string m_StateKey = "door_open";

    public static IReadOnlyList<DoorController> ActiveDoors => s_ActiveDoors;

    public void Start()
    {
        if (!s_ActiveDoors.Contains(this))
            s_ActiveDoors.Add(this);

        if (OptionalConfigAssetHandle > 0)
        {
            DoorConfig cfg = ScriptableObject.LoadByHandle<DoorConfig>((ulong)OptionalConfigAssetHandle, isolatedCopy: true);
            OpenSpeed = cfg.OpenSpeed;
            Locked = cfg.LockedByDefault;
        }

        if (DoorLeaf is null || !DoorLeaf.IsValid)
        {
            var children = Entity.Children;
            for (int i = 0; i < children.Count; ++i)
            {
                if (children[i].Name.StartsWith("DoorLeaf", StringComparison.Ordinal))
                {
                    DoorLeaf = children[i];
                    break;
                }
            }
        }

        if (DoorLeaf is not null && DoorLeaf.IsValid && DoorLeaf.HasComponent<Transform>())
        {
            m_ClosedLocalPos = DoorLeaf.GetComponent<Transform>().LocalPosition;
            m_HasClosedPose = true;
        }

        if (SceneInstances.TryGetOwner(Entity, out string owner, out ulong localId))
        {
            PlacementKey = owner;
            m_StateKey = $"door/{localId}/open";
        }
        if (!string.IsNullOrEmpty(PlacementKey)
            && SceneInstances.TryGetStateValue(Entity, PlacementKey, m_StateKey, out string saved)
            && saved == "1")
        {
            RestoreOpenedStateImmediate();
            return;
        }

        State = Locked ? DoorState.Locked : DoorState.Closed;
        OpenProgress = 0.0f;
        ApplyLeafPoseAndCollision();
    }

    public void OnDestroy()
    {
        s_ActiveDoors.Remove(this);
    }

    public void Update()
    {
        float dt = Time.DeltaTime;
        if (dt <= 0.0f)
            return;

        if (State == DoorState.Opening)
        {
            OpenProgress = Math.Min(1.0f, OpenProgress + Math.Max(0.1f, OpenSpeed) * dt);
            ApplyLeafPoseAndCollision();
            if (OpenProgress >= 1.0f)
            {
                State = DoorState.Open;
                OpenEventCount += 1;
                PersistState("1");
            }
        }
        else if (State == DoorState.Closing)
        {
            OpenProgress = Math.Max(0.0f, OpenProgress - Math.Max(0.1f, OpenSpeed) * dt);
            ApplyLeafPoseAndCollision();
            if (OpenProgress <= 0.0f)
            {
                State = Locked ? DoorState.Locked : DoorState.Closed;
                PersistState("0");
            }
        }
    }

    public bool TryInteract(Entity? actor)
    {
        if (State == DoorState.Locked || Locked)
            return false;

        if (State == DoorState.Closed || State == DoorState.Closing)
        {
            State = DoorState.Opening;
            return true;
        }

        if (State == DoorState.Open || State == DoorState.Opening)
        {
            if (IsActorBlockingDoorway(actor))
                return false;
            State = DoorState.Closing;
            return true;
        }
        return false;
    }

    public bool RequestOpen()
    {
        if (Locked || State == DoorState.Locked || State == DoorState.Open || State == DoorState.Opening)
            return false;
        State = DoorState.Opening;
        return true;
    }

    public void Close()
    {
        if (State == DoorState.Closed || State == DoorState.Locked)
            return;
        State = DoorState.Closing;
    }

    public void SetLocked(bool locked)
    {
        Locked = locked;
        if (locked && State == DoorState.Closed)
            State = DoorState.Locked;
        else if (!locked && State == DoorState.Locked)
            State = DoorState.Closed;
    }

    /// <summary>
    /// Restores an already-opened door immediately (e.g. after SceneInstance reload)
    /// without re-firing OpenEventCount.
    /// </summary>
    public void RestoreOpenedStateImmediate()
    {
        Locked = false;
        OpenProgress = 1.0f;
        State = DoorState.Open;
        ApplyLeafPoseAndCollision();
    }

    public void ResetState()
    {
        OpenProgress = 0.0f;
        OpenEventCount = 0;
        State = Locked ? DoorState.Locked : DoorState.Closed;
        ApplyLeafPoseAndCollision();
        PersistState("0");
    }

    private bool IsActorBlockingDoorway(Entity? actor)
    {
        Entity? check = actor ?? TriggerPlayer;
        if (check is null || !check.IsValid || !check.HasComponent<Transform>() || !Entity.HasComponent<Transform>())
            return false;
        Vector3 a = check.GetComponent<Transform>().Position;
        Vector3 d = Entity.GetComponent<Transform>().Position;
        float dx = a.X - d.X;
        float dz = a.Z - d.Z;
        return (dx * dx + dz * dz) < 0.65f * 0.65f;
    }

    private void ApplyLeafPoseAndCollision()
    {
        if (DoorLeaf is null || !DoorLeaf.IsValid)
            return;
        if (m_HasClosedPose && DoorLeaf.HasComponent<Transform>())
        {
            Vector3 target = new Vector3(
                m_ClosedLocalPos.X + SlideDistance * OpenProgress,
                m_ClosedLocalPos.Y,
                m_ClosedLocalPos.Z);
            DoorLeaf.GetComponent<Transform>().LocalPosition = target;
        }
        if (DoorLeaf.HasComponent<BoxCollider3D>())
        {
            DoorLeaf.GetComponent<BoxCollider3D>().Enabled = OpenProgress < 0.85f;
        }
    }

    private void PersistState(string openFlag)
    {
        if (!string.IsNullOrEmpty(PlacementKey))
            SceneInstances.SetStateValue(Entity, PlacementKey, m_StateKey, openFlag);
    }
}
