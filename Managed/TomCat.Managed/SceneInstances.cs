namespace TomCat;

/// <summary>
/// Generation-checked runtime handle for a repeatable SceneInstance (v1.3 I2).
/// </summary>
public readonly struct SceneInstanceHandle : IEquatable<SceneInstanceHandle>
{
	public ulong Packed { get; }

	public SceneInstanceHandle(ulong packed) => Packed = packed;

	public uint Slot => (uint)(Packed & 0xFFFFFFFFUL);
	public uint Generation => (uint)(Packed >> 32);
	public bool IsValid => Slot != 0 && Generation != 0;

	public bool Equals(SceneInstanceHandle other) => Packed == other.Packed;
	public override bool Equals(object? obj) => obj is SceneInstanceHandle other && Equals(other);
	public override int GetHashCode() => Packed.GetHashCode();
	public static bool operator ==(SceneInstanceHandle left, SceneInstanceHandle right) => left.Equals(right);
	public static bool operator !=(SceneInstanceHandle left, SceneInstanceHandle right) => !left.Equals(right);
	public override string ToString() => $"SceneInstance({Slot}:gen{Generation})";
}

/// <summary>
/// Minimal C# runtime API for repeatable lightweight SceneInstances (v1.3 Ch.04 I2).
/// </summary>
public static class SceneInstances
{
	/// <summary>Returns the stable placement and template-local identity of an instantiated entity.</summary>
	public static bool TryGetOwner(Entity entity, out string placementKey, out ulong templateId) =>
		NativeBridge.TryGetOwner(entity, out placementKey, out templateId);

	public static SceneInstanceHandle InstantiateFromSceneAsset(
		Entity? context,
		ulong sceneAssetHandle,
		string placementKey,
		Vector3 position,
		Vector3 rotation = default,
		Vector3? scale = null)
	{
		Vector3 effectiveScale = scale ?? new Vector3(1.0f, 1.0f, 1.0f);
		ulong packed = NativeBridge.SceneInstanceInstantiate(
			context, sceneAssetHandle, placementKey, position, rotation, effectiveScale);
		return new SceneInstanceHandle(packed);
	}

	public static bool IsAlive(Entity? context, SceneInstanceHandle handle) =>
		handle.IsValid && NativeBridge.SceneInstanceIsAlive(context, handle.Packed);

	public static Entity? ResolveEntityByName(Entity? context, SceneInstanceHandle handle, string entityName) =>
		handle.IsValid ? NativeBridge.SceneInstanceResolveEntityByName(context, handle.Packed, entityName) : null;

	public static bool UnloadInstance(Entity? context, SceneInstanceHandle handle, bool saveState = true) =>
		handle.IsValid && NativeBridge.SceneInstanceUnload(context, handle.Packed, saveState);

	public static bool SetStateValue(Entity? context, string placementKey, string key, string value) =>
		NativeBridge.SceneInstanceSetState(context, placementKey, key, value);

	public static bool TryGetStateValue(Entity? context, string placementKey, string key, out string value) =>
		NativeBridge.SceneInstanceTryGetState(context, placementKey, key, out value);
}
