using System;
using TomCat;

public sealed class MaterialOrbit : MonoBehaviour
{
    float elapsed;

    private void Update()
    {
        elapsed += Time.deltaTime;
        float a = .46f * MathF.Sin(elapsed * .72f);
        float radius = 8.6f + .6f * MathF.Cos(elapsed * .72f);
        Transform.Position = new Vector3(radius * MathF.Sin(a), 3.5f, 2.25f - radius * MathF.Cos(a));
        Transform.RotationEuler = new Vector3(MathF.Atan2(3.5f, radius), -a, 0f);
    }
}
