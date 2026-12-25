using System;
using TomCat;

namespace PathVillage;

/// <summary>
/// Playable I1/I3 player controller: WASD movement via CharacterController3D,
/// E-key deterministic closest-door interaction, and F-key Spline follow toggle.
/// </summary>
public sealed class PlayerMover : MonoBehaviour
{
    public float MoveSpeed = 5.5f;
    public float InteractRadius = 3.0f;
    public bool FollowSplineMode = false;

    public string ActiveHint { get; private set; } = string.Empty;

    public void Update()
    {
        if (Input.WasKeyPressed(KeyCode.F))
            FollowSplineMode = !FollowSplineMode;

        DoorController? nearest = FindNearestDoor();
        ActiveHint = nearest is not null ? nearest.PromptText : string.Empty;

        if (Input.WasKeyPressed(KeyCode.E) && nearest is not null)
        {
            nearest.TryInteract(Entity);
        }

        if (FollowSplineMode)
            return;

        float x = 0.0f;
        float z = 0.0f;
        if (Input.IsKeyHeld(KeyCode.W) || Input.IsKeyHeld(KeyCode.Up)) z += 1.0f;
        if (Input.IsKeyHeld(KeyCode.S) || Input.IsKeyHeld(KeyCode.Down)) z -= 1.0f;
        if (Input.IsKeyHeld(KeyCode.D) || Input.IsKeyHeld(KeyCode.Right)) x += 1.0f;
        if (Input.IsKeyHeld(KeyCode.A) || Input.IsKeyHeld(KeyCode.Left)) x -= 1.0f;

        float lenSq = x * x + z * z;
        if (lenSq <= 1e-5f)
            return;

        float invLen = 1.0f / (float)Math.Sqrt(lenSq);
        float dt = Time.DeltaTime;
        Vector3 move = new Vector3(x * invLen * MoveSpeed * dt, 0.0f, z * invLen * MoveSpeed * dt);

        if (Entity.HasComponent<CharacterController3D>())
        {
            Entity.GetComponent<CharacterController3D>().Move(move, dt);
        }
        else if (Entity.HasComponent<Transform>())
        {
            var tr = Entity.GetComponent<Transform>();
            tr.Position = new Vector3(tr.Position.X + move.X, tr.Position.Y, tr.Position.Z + move.Z);
        }
    }

    private DoorController? FindNearestDoor()
    {
        if (!Entity.HasComponent<Transform>())
            return null;
        Vector3 myPos = Entity.GetComponent<Transform>().Position;
        float bestDistSq = InteractRadius * InteractRadius;
        DoorController? best = null;
        ulong bestId = ulong.MaxValue;

        var doors = DoorController.ActiveDoors;
        for (int i = 0; i < doors.Count; ++i)
        {
            DoorController d = doors[i];
            if (d is null || !d.Entity.IsValid || !d.Entity.HasComponent<Transform>())
                continue;
            Vector3 p = d.Entity.GetComponent<Transform>().Position;
            float dx = p.X - myPos.X;
            float dz = p.Z - myPos.Z;
            float distSq = dx * dx + dz * dz;
            if (distSq > d.InteractionRange * d.InteractionRange)
                continue;
            if (distSq < bestDistSq - 1e-4f || (Math.Abs(distSq - bestDistSq) <= 1e-4f && d.Entity.Id < bestId))
            {
                bestDistSq = distSq;
                best = d;
                bestId = d.Entity.Id;
            }
        }
        return best;
    }
}
