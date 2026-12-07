using System;
using TomCat;

public sealed class StudioShowcase : MonoBehaviour
{
    private static readonly uint[] ClothNormalSlots =
    {
        11, 12, 13, 14, 15,
        18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30
    };

    private Transform? keyLight;
    private Transform? coolFill;
    private Transform? warmRim;
    private Transform? showcaseCamera;
    private MeshRenderer? meshRenderer;

    private float elapsed;
    private float orbitAngle;
    private float normalToggleTimer;
    private bool orbitLights = true;
    private bool normalMapsEnabled = true;
    private bool initializedNormals;

    private void Start()
    {
        keyLight = World.Find("Key Light")?.GetComponent<Transform>();
        coolFill = World.Find("Hybrid Cool Fill")?.GetComponent<Transform>();
        warmRim = World.Find("Hybrid Warm Rim")?.GetComponent<Transform>();
        showcaseCamera = World.Find("Showcase Camera")?.GetComponent<Transform>();
        meshRenderer = GetComponent<MeshRenderer>();

        Log.Info("[StudioShowcase] Ready | Orbiting 3-point studio lighting + Normal Map A/B (N: toggle, Space: pause)");
    }

    private void Update()
    {
        float dt = MathF.Min(Time.deltaTime, 0.05f);
        elapsed += dt;

        if (!initializedNormals && elapsed >= 0.15f)
        {
            initializedNormals = true;
            ApplyNormalMaps(true);
        }

        if (Input.GetKeyDown(KeyCode.Space))
        {
            orbitLights = !orbitLights;
            Log.Info(orbitLights ? "[StudioShowcase] Light orbit: RESUMED" : "[StudioShowcase] Light orbit: PAUSED");
        }

        if (Input.GetKeyDown(KeyCode.N))
        {
            normalToggleTimer = 0.0f;
            ApplyNormalMaps(!normalMapsEnabled);
        }

        if (orbitLights)
        {
            orbitAngle += dt * 1.45f;

            if (keyLight is not null)
                keyLight.RotationEuler = new Vector3(0.58f, -0.52f + orbitAngle, 0.0f);

            if (coolFill is not null)
            {
                float a = -0.6947f + orbitAngle;
                coolFill.Position = new Vector3(MathF.Cos(a) * 1.562f, 1.55f, MathF.Sin(a) * 1.562f);
            }

            if (warmRim is not null)
            {
                float a = 2.4038f + orbitAngle;
                warmRim.Position = new Vector3(MathF.Cos(a) * 1.487f, 1.65f, MathF.Sin(a) * 1.487f);
            }

            Transform.RotationEuler = new Vector3(0.0f, MathF.PI + 0.35f * MathF.Sin(elapsed * 0.85f), 0.0f);

            // Smooth camera dolly between full-body lighting view and close-up normal-map detail view
            if (showcaseCamera is not null)
            {
                float zoom = 0.5f - 0.5f * MathF.Cos(MathF.Max(0.0f, elapsed - 1.5f) * 0.72f);
                float camZ = -2.95f + 1.30f * zoom;
                float camY = 0.88f + 0.24f * zoom;
                showcaseCamera.Position = new Vector3(0.0f, camY, camZ);
            }
        }

        normalToggleTimer += dt;
        if (initializedNormals && normalToggleTimer >= 1.9f)
        {
            normalToggleTimer = 0.0f;
            ApplyNormalMaps(!normalMapsEnabled);
        }
    }

    private void ApplyNormalMaps(bool enabled)
    {
        normalMapsEnabled = enabled;
        if (meshRenderer is null)
            return;

        float clothScale = enabled ? 1.35f : 0.0f;
        float skinScale = enabled ? 0.35f : 0.0f;

        try
        {
            meshRenderer.MaterialInstance(10).NormalScale = skinScale;
            for (int i = 0; i < ClothNormalSlots.Length; i++)
                meshRenderer.MaterialInstance(ClothNormalSlots[i]).NormalScale = clothScale;

            Log.Info(enabled
                ? "[StudioShowcase] Normal Maps: ON (cloth=1.35, skin=0.35)"
                : "[StudioShowcase] Normal Maps: OFF (flat geometric normals)");
        }
        catch (Exception ex)
        {
            Log.Info("[StudioShowcase] MaterialInstance deferred: " + ex.Message);
        }
    }
}
