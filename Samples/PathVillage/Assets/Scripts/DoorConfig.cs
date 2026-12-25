using TomCat;

namespace PathVillage;

/// <summary>
/// Optional ScriptableObject authoring config for a Door (E4).
/// PathVillage runs cleanly both with and without this asset; Play mode never mutates it.
/// </summary>
[CreateAssetMenu(MenuName = "PathVillage/Door Config", FileName = "DoorConfig", Order = 1)]
public sealed class DoorConfig : ScriptableObject
{
    public float OpenSpeed = 2.0f;
    public bool LockedByDefault = false;
    public long IconAssetHandle = 0;
}
