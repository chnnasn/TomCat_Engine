using TomCat.Interop;

namespace TomCat;

public sealed partial class ParticleSystem2D
{
	/// <summary>Starts emitting. <paramref name="restart"/> clears live particles and the emission clock first.</summary>
	public void Play(bool restart = true) => NativeBridge.ParticlePlay(Entity, restart);

	/// <summary>Stops emitting. Live particles finish their lifetime unless <paramref name="clear"/> is true.</summary>
	public void Stop(bool clear = false) => NativeBridge.ParticleStop(Entity, clear);

	public bool IsPlaying => NativeBridge.ParticleGetState(Entity).Playing;

	/// <summary>Particles currently alive.</summary>
	public int ParticleCount => (int)NativeBridge.ParticleGetState(Entity).AliveCount;
}

/// <summary>
/// Runtime overrides for material parameters and textures. A material is a
/// shared asset: every SpriteRenderer that references the handle changes
/// together, from the next rendered frame. Use separate material assets when
/// sprites need independent values (for example per-cell highlight), or put
/// per-sprite data in SpriteRenderer.Color, which reaches custom shaders as the
/// vertex color. Overrides are runtime-only and reset when Play starts or stops.
/// A parameter that the material already declares must keep its type; a new
/// name is added. Names are the shader's uniform names.
/// </summary>
public static class MaterialAssets
{
	private const uint Bool = 1, Int = 2, Float = 3, Float2 = 4, Float3 = 5, Float4 = 6;

	public static void SetBool(AssetRef<MaterialAsset> material, string name, bool value) =>
		Set(material, name, Bool, new NativeVector4 { X = value ? 1 : 0 }, "MaterialAssets.SetBool");

	public static void SetInt(AssetRef<MaterialAsset> material, string name, int value)
	{
		if (value is < -(1 << 24) or > (1 << 24))
			throw new ArgumentOutOfRangeException(nameof(value), "Integer material parameters must be within +/-16777216.");
		Set(material, name, Int, new NativeVector4 { X = value }, "MaterialAssets.SetInt");
	}

	public static void SetFloat(AssetRef<MaterialAsset> material, string name, float value) =>
		Set(material, name, Float, new NativeVector4 { X = value }, "MaterialAssets.SetFloat");

	public static void SetVector(AssetRef<MaterialAsset> material, string name, Vector2 value) =>
		Set(material, name, Float2, new NativeVector4 { X = value.X, Y = value.Y }, "MaterialAssets.SetVector");

	public static void SetVector(AssetRef<MaterialAsset> material, string name, Vector3 value) =>
		Set(material, name, Float3, new NativeVector4 { X = value.X, Y = value.Y, Z = value.Z },
			"MaterialAssets.SetVector");

	public static void SetVector(AssetRef<MaterialAsset> material, string name, Vector4 value) =>
		Set(material, name, Float4, new NativeVector4 { X = value.X, Y = value.Y, Z = value.Z, W = value.W },
			"MaterialAssets.SetVector");

	public static void SetColor(AssetRef<MaterialAsset> material, string name, Color value) =>
		Set(material, name, Float4, new NativeVector4 { X = value.R, Y = value.G, Z = value.B, W = value.A },
			"MaterialAssets.SetColor");

	/// <summary>Binds a texture to a sampler declared by the material shader.</summary>
	public static void SetTexture(AssetRef<MaterialAsset> material, string name,
		AssetRef<Texture2DAsset> texture)
	{
		RequireMaterial(material);
		NativeBridge.MaterialSetTexture(material.Handle, name, texture.Handle);
	}

	/// <summary>Drops every runtime override; materials return to their authored values.</summary>
	public static void ClearOverrides() => NativeBridge.MaterialClearOverrides();

	private static void Set(AssetRef<MaterialAsset> material, string name, uint type,
		NativeVector4 value, string operation)
	{
		RequireMaterial(material);
		NativeBridge.MaterialSetParameter(material.Handle, name, type, value, operation);
	}

	private static void RequireMaterial(AssetRef<MaterialAsset> material)
	{
		if (material.Handle == 0)
			throw new ArgumentException("Material handle is empty.", nameof(material));
	}
}
