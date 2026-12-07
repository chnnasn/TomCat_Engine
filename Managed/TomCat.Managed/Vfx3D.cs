namespace TomCat;

public sealed partial class ParticleSystem3D
{
    public void Play() => NativeBridge.ControlParticle3D(Entity, 0);
    public void Stop(bool clear = false)
    {
        NativeBridge.ControlParticle3D(Entity, 1);
        if (clear) NativeBridge.ControlParticle3D(Entity, 2);
    }
    public void Clear() => NativeBridge.ControlParticle3D(Entity, 2);
    public void Emit(int count) => NativeBridge.ControlParticle3D(Entity, 3, count);
    public int ParticleCount => NativeBridge.ControlParticle3D(Entity, 4);
    public bool IsAlive => ParticleCount > 0 || Emitting;
}

public sealed partial class TrailRenderer3D
{
    public void Clear() => NativeBridge.ClearTrail3D(Entity);
}

[RegisteredComponent(0x9f00000000000008UL)]
public sealed partial class LineRenderer : IEntityComponent
{
    public const ulong RegisteredTypeId = 0x9f00000000000008UL;
    internal LineRenderer(Entity entity) => Entity = entity;
    public Entity Entity { get; }

    public void SetPositions(Vector3[] positions, bool worldSpace = false)
    {
        ArgumentNullException.ThrowIfNull(positions);
        NativeBridge.SetLinePoints(Entity, positions, worldSpace);
    }

    public void SetPositions(ReadOnlySpan<Vector3> positions, bool worldSpace = false) =>
        NativeBridge.SetLinePoints(Entity, positions, worldSpace);

    public void ClearPositions() => NativeBridge.SetLinePoints(Entity, ReadOnlySpan<Vector3>.Empty, false);
}
