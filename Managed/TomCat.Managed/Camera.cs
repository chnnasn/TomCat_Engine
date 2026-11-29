namespace TomCat;

public sealed partial class Camera
{
    /// <summary>
    /// Half of <see cref="OrthographicSize"/>: the distance from the camera to the
    /// top (or bottom) edge of the view in world units. Use this when porting
    /// Unity or Godot values, whose orthographic size is already half height.
    /// </summary>
    public float OrthographicHalfHeight
    {
        get => OrthographicSize * 0.5f;
        set => OrthographicSize = value * 2.0f;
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
}
