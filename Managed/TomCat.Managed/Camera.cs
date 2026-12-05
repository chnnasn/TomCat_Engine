namespace TomCat;

public sealed partial class Camera
{
    /// <summary>Builds a world ray from the near plane through a top-left-origin window pixel.</summary>
    public Ray3D ScreenPointToRay(Vector2 screenPoint) => NativeBridge.ScreenRay(Entity, screenPoint);

    /// <summary>
    /// The same value as <see cref="OrthographicSize"/>: the distance from the
    /// camera to the top (or bottom) edge of the view in world units. Retained
    /// as the porting name for Unity and Godot orthographic sizes.
    /// </summary>
    public float OrthographicHalfHeight
    {
        get => OrthographicSize;
        set => OrthographicSize = value;
    }

    /// <summary>
    /// Compat alias for the pre-Unity semantic: the full visible height in
    /// world units (top minus bottom), twice <see cref="OrthographicSize"/>.
    /// </summary>
    public float OrthographicFullHeight
    {
        get => OrthographicSize * 2.0f;
        set => OrthographicSize = value * 0.5f;
    }

    /// <summary>
    /// Maps a screen point (window coordinates, top-left origin, the same space
    /// as <see cref="Input.MousePosition"/>) to the world z = 0 plane. It uses the
    /// projection the renderer actually draws with, so PixelPerfectCamera2D zoom
    /// and letterboxing are included; deriving it from
    /// <see cref="OrthographicSize"/> is wrong whenever pixel-perfect is on.
    /// </summary>
    public Vector3 ScreenToWorldPoint(Vector2 screenPoint) =>
        NativeBridge.CameraScreenToWorld(Entity, screenPoint);

    /// <summary>Inverse of <see cref="ScreenToWorldPoint"/>; feeds <see cref="Input.SimulateMouseClick"/>.</summary>
    public Vector2 WorldToScreenPoint(Vector3 worldPoint) =>
        NativeBridge.CameraWorldToScreen(Entity, worldPoint);

    /// <summary>
    /// Maps a world point through this camera into <paramref name="target"/>'s
    /// local space (see <see cref="RectTransform.TryScreenPointToLocalPoint"/>),
    /// for selection boxes, health bars or damage numbers that must sit on a
    /// world object at any window size or aspect ratio.
    /// </summary>
    public bool TryWorldToCanvasLocalPoint(Vector3 worldPoint, RectTransform target,
        out Vector2 localPoint)
    {
        ArgumentNullException.ThrowIfNull(target);
        return target.TryScreenPointToLocalPoint(WorldToScreenPoint(worldPoint), out localPoint);
    }

    /// <summary>Throwing form of <see cref="TryWorldToCanvasLocalPoint"/>.</summary>
    public Vector2 WorldToCanvasLocalPoint(Vector3 worldPoint, RectTransform target)
    {
        ArgumentNullException.ThrowIfNull(target);
        return target.ScreenPointToLocalPoint(WorldToScreenPoint(worldPoint));
    }

    /// <summary>
    /// Size in <paramref name="target"/>'s canvas units of a world-space
    /// extent centred on <paramref name="worldCenter"/>, e.g. one grid cell, so
    /// a UI frame can be sized to cover it instead of using a fixed
    /// pixels-per-unit constant.
    /// </summary>
    public Vector2 WorldSizeToCanvasSize(Vector3 worldCenter, Vector2 worldSize,
        RectTransform target)
    {
        ArgumentNullException.ThrowIfNull(target);
        Vector3 half = new(worldSize.X * 0.5f, worldSize.Y * 0.5f, 0.0f);
        Vector2 minimum = WorldToCanvasLocalPoint(worldCenter - half, target);
        Vector2 maximum = WorldToCanvasLocalPoint(worldCenter + half, target);
        return new Vector2(MathF.Abs(maximum.X - minimum.X), MathF.Abs(maximum.Y - minimum.Y));
    }
}
