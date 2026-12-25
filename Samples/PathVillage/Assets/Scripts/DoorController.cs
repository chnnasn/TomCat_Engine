using TomCat;

namespace PathVillage;

/// <summary>
/// Interactive door controller for PathVillage.
/// Authoring defaults live directly on the component (no SO required); an optional
/// DoorConfig asset handle can be supplied for shared tuning without runtime write-back.
/// </summary>
public sealed class DoorController : MonoBehaviour
{
    public float OpenSpeed = 2.0f;
    public bool Locked = false;
    public long OptionalConfigAssetHandle = 0;

    [SceneReference]
    public Entity? TriggerPlayer;

    public bool IsOpen { get; private set; }
    public int OpenEventCount { get; private set; }
    public float OpenProgress { get; private set; }

    public void Start()
    {
        if (OptionalConfigAssetHandle > 0)
        {
            DoorConfig cfg = ScriptableObject.LoadByHandle<DoorConfig>((ulong)OptionalConfigAssetHandle, isolatedCopy: true);
            OpenSpeed = cfg.OpenSpeed;
            Locked = cfg.LockedByDefault;
        }
    }

    public bool RequestOpen()
    {
        if (Locked || IsOpen)
            return false;
        IsOpen = true;
        OpenProgress = 1.0f;
        OpenEventCount += 1;
        return true;
    }

    public void Close()
    {
        IsOpen = false;
        OpenProgress = 0.0f;
    }

    public void ResetState()
    {
        IsOpen = false;
        OpenProgress = 0.0f;
        OpenEventCount = 0;
    }
}
