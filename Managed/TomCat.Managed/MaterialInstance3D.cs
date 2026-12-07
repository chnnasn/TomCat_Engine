namespace TomCat;

public enum PbrRenderMode { Opaque, AlphaCutout, Transparent }
public enum ShadingModel3D { PBR = 0, Toon = 1, Unlit = 2 }
public enum PbrTextureSlot { Albedo, Normal, MetallicRoughness, Occlusion, Emissive }

/// <summary>Runtime overrides for one submesh of one renderer.</summary>
public readonly struct MaterialInstance3D
{
    private readonly Entity entity;
    private readonly uint slot;
    internal MaterialInstance3D(Entity entity,uint slot) { this.entity=entity; this.slot=slot; }
    private void Set(int field,Vector4 value)=>NativeBridge.SetInstanceValue(entity,slot,field,value);
    private void Scalar(int field,float value)=>Set(field,new(value,0,0,0));
    public Vector4 BaseColor { set => Set(0,value); }
    public float Metallic { set => Scalar(1,value); }
    public float Roughness { set => Scalar(2,value); }
    public float AO { set => Scalar(3,value); }
    public Vector4 Emission { set => Set(4,value); }
    public float AlphaCutoff { set => Scalar(5,value); }
    public float NormalScale { set => Scalar(6,value); }
    public Vector4 UVScaleOffset { set => Set(7,value); }
    public PbrRenderMode RenderMode { set => Scalar(8,(float)value); }
    public bool DoubleSided { set => Scalar(9,value?1:0); }
    public ShadingModel3D ShadingModel { set => Scalar(15, (float)value); }
    public int ToonSteps { set => Scalar(16, Math.Clamp(value, 2, 8)); }
    public Vector4 RimColor { set => Set(17, value); }
    public float RimPower { set => Scalar(18, value); }
    public bool Additive { set => Scalar(19, value ? 1 : 0); }
    public void SetTexture(PbrTextureSlot map,AssetRef<Texture2DAsset> texture)=>
        NativeBridge.SetInstanceValue(entity,slot,10+(int)map,default,texture.Handle);
}
