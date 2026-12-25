using TomCat;

namespace PathVillage.Themes;

/// <summary>
/// Second [CreateAssetMenu] ScriptableObject in a separate namespace with distinct fields
/// to verify E4 dynamic type discovery and creation menu generation.
/// </summary>
[CreateAssetMenu(MenuName = "PathVillage/Theme Config", FileName = "VillageTheme", Order = 2)]
public sealed class VillageThemeConfig : ScriptableObject
{
    public string PaletteName = "GoldenDusk";
    public float AmbientIntensity = 0.85f;
    public int LampSpacingMeters = 8;
    public bool EnableFog = true;
}
