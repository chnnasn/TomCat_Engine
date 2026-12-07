// Clukay Hybrid NPR + PBR Character Shader for TomCat Engine (OpenGL 4.5+ / Vulkan 1.2)
// Faithfully reproduces ClukayHybridLight & EvaluateClukaySurface:
// - Soft half-Lambert toon ramp with per-material shadow tint
// - RMO (R=Roughness, G=Metallic, B=Occlusion) GGX PBR specular
// - Two-lobe Kajiya-Kay anisotropic hair highlight via hair specular mask
// - Wrapped skin subsurface scatter, fabric sheen, derivative cotangent normals, IBL & shadows

#type vertex
#version 450 core

layout(std140, binding=0) uniform Camera { mat4 u_VP; mat4 u_InverseVP; vec4 u_CameraPosition; };
struct MaterialEntry { vec4 UVScaleOffset, MaterialParams, Stylized; ivec4 Maps; };
layout(std140, binding=3) uniform Material3D { MaterialEntry u_Materials[64]; };

layout(location=0) in vec3 a_Position;
layout(location=1) in vec3 a_Normal;
layout(location=2) in vec2 a_UV;
layout(location=3) in vec4 a_Tangent;
layout(location=4) in mat4 a_Model;
layout(location=8) in vec4 a_Color;
layout(location=9) in vec4 a_Params;
layout(location=10) in vec4 a_Emission;
layout(location=11) in ivec4 a_Entity;

layout(location=0) out vec3 v_Position;
layout(location=1) out vec3 v_Normal;
layout(location=2) out vec2 v_UV;
layout(location=3) flat out vec4 u_Color;
layout(location=4) flat out vec4 u_Params;
layout(location=5) flat out vec4 u_Emission;
layout(location=6) flat out ivec4 u_Entity;
layout(location=7) out vec4 v_Tangent;

void main() {
    vec4 w = a_Model * vec4(a_Position, 1.0);
    mat3 basis = mat3(a_Model);
    v_Position = w.xyz;
    v_Normal = normalize(transpose(inverse(basis)) * a_Normal);
    int matIdx = a_Entity.y >= 0 ? clamp(a_Entity.y >> 8, 0, 63) : 0;
    vec4 uvso = u_Materials[matIdx].UVScaleOffset;
    v_UV = (a_UV + vec2(a_Entity.zw)) * uvso.xy + uvso.zw;
    u_Color = a_Color;
    u_Params = a_Params;
    u_Emission = a_Emission;
    u_Entity = a_Entity;
    v_Tangent = vec4(normalize(basis * a_Tangent.xyz), a_Tangent.w);
    gl_Position = u_VP * w;
}

#type fragment
#version 450 core

layout(std140, binding=0) uniform Camera { mat4 u_VP; mat4 u_InverseVP; vec4 u_CameraPosition; };
struct Light { vec4 positionType; vec4 directionRange; vec4 colorIntensity; vec4 cone; };
layout(std140, binding=2) uniform Lighting {
    mat4 u_ShadowVP; vec4 u_Sky; vec4 u_Ground; vec4 u_Environment; vec4 u_Shadow;
    ivec4 u_Counts; Light u_Lights[16]; mat4 u_Cascades[4], u_Spots[2]; vec4 u_Splits, u_ViewDepth; ivec4 u_SpotIndices;
};
struct MaterialEntry { vec4 UVScaleOffset, MaterialParams, Stylized; ivec4 Maps; };
layout(std140, binding=3) uniform Material3D { MaterialEntry u_Materials[64]; };

layout(binding=0) uniform sampler2D u_ShadowMap;
layout(binding=1) uniform sampler2D u_Panorama;
layout(binding=2) uniform sampler2D u_Albedos[16];
layout(binding=18) uniform sampler2D u_Irradiance;
layout(binding=19) uniform sampler2D u_Prefilter;
layout(binding=20) uniform sampler2D u_Brdf;
layout(binding=21) uniform sampler2D u_SpotMap;

layout(location=0) in vec3 v_Position;
layout(location=1) in vec3 v_Normal;
layout(location=2) in vec2 v_UV;
layout(location=3) flat in vec4 u_Color;
layout(location=4) flat in vec4 u_Params;
layout(location=5) flat in vec4 u_Emission;
layout(location=6) flat in ivec4 u_Entity;
layout(location=7) in vec4 v_Tangent;

layout(location=0) out vec4 color;
layout(location=1) out int entity;

const float PI = 3.14159265359;

vec4 sampleSlot(int idx, vec2 uv, vec2 dx, vec2 dy) {
    switch (idx) {
        case 0: return textureGrad(u_Albedos[0], uv, dx, dy);
        case 1: return textureGrad(u_Albedos[1], uv, dx, dy);
        case 2: return textureGrad(u_Albedos[2], uv, dx, dy);
        case 3: return textureGrad(u_Albedos[3], uv, dx, dy);
        case 4: return textureGrad(u_Albedos[4], uv, dx, dy);
        case 5: return textureGrad(u_Albedos[5], uv, dx, dy);
        case 6: return textureGrad(u_Albedos[6], uv, dx, dy);
        case 7: return textureGrad(u_Albedos[7], uv, dx, dy);
        case 8: return textureGrad(u_Albedos[8], uv, dx, dy);
        case 9: return textureGrad(u_Albedos[9], uv, dx, dy);
        case 10: return textureGrad(u_Albedos[10], uv, dx, dy);
        case 11: return textureGrad(u_Albedos[11], uv, dx, dy);
        case 12: return textureGrad(u_Albedos[12], uv, dx, dy);
        case 13: return textureGrad(u_Albedos[13], uv, dx, dy);
        case 14: return textureGrad(u_Albedos[14], uv, dx, dy);
        case 15: return textureGrad(u_Albedos[15], uv, dx, dy);
        default: return vec4(1.0);
    }
}

vec2 envUV(vec3 d) { return vec2(atan(d.z, d.x) / (2.0 * PI) + 0.5, asin(clamp(d.y, -1.0, 1.0)) / PI + 0.5); }

vec3 sampleEnv(vec3 d) {
    float c = cos(u_Environment.x), s = sin(u_Environment.x);
    d = vec3(c * d.x + s * d.z, d.y, -s * d.x + c * d.z);
    if (u_Environment.z > 0.5)
        return textureLod(u_Panorama, envUV(d), 0.0).rgb * u_Sky.a;
    return mix(u_Ground.rgb, u_Sky.rgb, smoothstep(-0.2, 0.6, d.y)) * u_Sky.a;
}

vec3 displayColor(vec3 linearColor) {
    if (u_Counts.y != 0) return linearColor;
    vec3 x = max(linearColor * u_Environment.y, vec3(0.0));
    x = clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
    return pow(x, vec3(1.0 / 2.2));
}

float shadowTile(sampler2D atlas, mat4 vp, vec2 offset, vec2 scale, float bias) {
    vec4 clip = vp * vec4(v_Position, 1.0);
    if (clip.w <= 0.0) return 1.0;
    vec3 p = clip.xyz / clip.w * 0.5 + 0.5;
    if (any(lessThan(p, vec3(0.0))) || any(greaterThan(p, vec3(1.0)))) return 1.0;
    vec2 texel = 1.0 / vec2(textureSize(atlas, 0));
    float sum = 0.0;
    for (int y = -1; y <= 1; y++)
        for (int x = -1; x <= 1; x++) {
            vec2 uv = clamp(offset + p.xy * scale + vec2(x, y) * texel, offset + 0.5 * texel, offset + scale - 0.5 * texel);
            sum += p.z - bias <= texture(atlas, uv).r ? 1.0 : 0.0;
        }
    return sum / 9.0;
}

float visibility(int index, vec3 n, vec3 l) {
    if ((u_Entity.y & 1) == 0) return 1.0;
    float slope = max(0.2, 1.0 - dot(n, l));
    if (u_Shadow.x > 0.5 && index == int(u_Shadow.w)) {
        float d = dot(vec4(v_Position, 1.0), u_ViewDepth);
        int c = int(d > u_Splits.x) + int(d > u_Splits.y) + int(d > u_Splits.z);
        if (d > u_Splits.w) return 1.0;
        return shadowTile(u_ShadowMap, u_Cascades[c], 0.5 * vec2(c % 2, c / 2), vec2(0.5), u_Shadow.y * slope);
    }
    return 1.0;
}

vec3 fresnelSchlick(vec3 f0, float vh) {
    return f0 + (1.0 - f0) * pow(1.0 - clamp(vh, 0.0, 1.0), 5.0);
}

vec3 evaluateHybridLight(vec3 base, vec3 N, vec3 V, vec3 strand, vec3 L, vec3 radiance, float vis,
    float rough, float metal, float npr, vec3 shadowTint, float threshold, float softness,
    float specStrength, float hair, float hairMask, float skin, float sheen) {
    float nl = dot(N, L);
    float nv = max(clamp(dot(N, V), 0.0, 1.0), 0.001);
    vec3 H = normalize(L + V + vec3(1e-6));
    float nh = clamp(dot(N, H), 0.0, 1.0);
    float vh = clamp(dot(V, H), 0.0, 1.0);
    float a = rough * rough;
    float a2 = a * a;
    float denom = nh * nh * (a2 - 1.0) + 1.0;
    float D = a2 / max(PI * denom * denom, 1e-6);
    float sl = clamp(nl, 0.0, 1.0);
    float Gvis = 0.5 / max(sl * sqrt(nv * nv * (1.0 - a2) + a2) + nv * sqrt(sl * sl * (1.0 - a2) + a2), 0.001);
    vec3 F = fresnelSchlick(mix(vec3(0.04), base, metal), vh);
    vec3 ggx = D * Gvis * F * sl;

    // Two-lobe Kajiya-Kay artistic hair specular
    vec3 t1 = normalize(strand + N * 0.12);
    vec3 t2 = normalize(strand + N * (-0.15));
    float th1 = dot(t1, H);
    float th2 = dot(t2, H);
    float h1 = pow(sqrt(clamp(1.0 - th1 * th1, 0.0, 1.0)), mix(160.0, 25.0, rough));
    float h2 = pow(sqrt(clamp(1.0 - th2 * th2, 0.0, 1.0)), 24.0);
    vec3 hairSpec = (h1 * 0.65 + h2 * 0.16) * hairMask * mix(vec3(0.7), base, 0.3) * smoothstep(-0.2, 0.6, nl);
    vec3 specular = mix(ggx, hairSpec, hair) * specStrength * radiance * vis;

    float halfLambert = nl * 0.5 + 0.5;
    float band = smoothstep(threshold - softness, threshold + softness, halfLambert);
    vec3 stylized = mix(shadowTint * 0.42, vec3(1.0), band);
    float wrapped = clamp((nl + 0.35) / 1.35, 0.0, 1.0);
    vec3 diffuse = base * (1.0 - metal) * (1.0 - F) * mix(vec3(sl), stylized, npr);
    diffuse += base * (1.0 - metal) * skin * vec3(1.0, 0.38, 0.24) * max(wrapped - sl, 0.0) * 0.32;
    float grazing = pow(1.0 - nv, 4.0) * sheen * sl * (1.0 - metal);
    return (diffuse + grazing * mix(vec3(1.0), base, 0.5)) * radiance * vis + specular;
}

void main() {
    vec2 uvDx = dFdx(v_UV), uvDy = dFdy(v_UV);
    vec4 base = u_Color;
    if (u_Params.w >= 0.0) base *= sampleSlot(int(u_Params.w), v_UV, uvDx, uvDy);
    if (u_Entity.y < 0) { color = vec4(displayColor(base.rgb), base.a); entity = -1; return; }

    int matIdx = clamp(u_Entity.y >> 8, 0, 63);
    vec4 u_MaterialParams = u_Materials[matIdx].MaterialParams;
    vec4 u_Stylized = u_Materials[matIdx].Stylized;
    ivec4 u_Maps = u_Materials[matIdx].Maps;

    if (u_MaterialParams.z == 1.0 && base.a < u_MaterialParams.y) discard;
    if (u_MaterialParams.w > 0.5) {
        if (base.a <= 0.1) discard;
        entity = u_Entity.x; color = vec4(0.0); return;
    }

    vec3 N = normalize(v_Normal);
    vec3 V = normalize(u_CameraPosition.xyz - v_Position);
    float faceSign = u_Emission.w != 0.0 && (gl_FrontFacing != (u_Emission.w > 0.0)) ? -1.0 : 1.0;
    N *= faceSign;

    // Derivative cotangent frame (matches ClukayCharacterCommon.hlsl for mirrored UV islands)
    vec3 dp1 = dFdx(v_Position), dp2 = dFdy(v_Position);
    vec2 du1 = uvDx, du2 = uvDy;
    vec3 p2 = cross(dp2, N), p1 = cross(N, dp1);
    vec3 T = p2 * du1.x + p1 * du2.x;
    vec3 B = p2 * du1.y + p1 * du2.y;
    float invMax = inversesqrt(max(max(dot(T, T), dot(B, B)), 1e-12));
    vec3 strand = normalize(B * invMax + vec3(0.0, 1e-5, 0.0));

    if (u_Maps.x >= 0 && u_MaterialParams.x > 0.001) {
        vec3 ts = sampleSlot(u_Maps.x, v_UV, uvDx, uvDy).xyz * 2.0 - 1.0;
        ts.xy *= u_MaterialParams.x;
        ts = normalize(ts);
        N = normalize(T * invMax * ts.x + B * invMax * ts.y + N * ts.z);
    }

    // RMO map: R = Roughness, G = Metallic, B = Occlusion
    float rough = clamp(u_Params.y, 0.12, 0.97);
    float metal = clamp(u_Params.x, 0.0, 1.0);
    float ao = clamp(u_Params.z, 0.0, 1.0);
    if (u_Maps.y >= 0) {
        vec3 rmo = sampleSlot(u_Maps.y, v_UV, uvDx, uvDy).rgb;
        rough = clamp(rmo.r, 0.12, 0.97);
        metal = clamp(rmo.g, 0.0, 1.0);
        ao = mix(1.0, rmo.b, 0.65);
    }
    float variance = dot(dFdx(N), dFdx(N)) + dot(dFdy(N), dFdy(N));
    rough = sqrt(clamp(rough * rough + min(variance * 0.5, 0.15), 0.015, 0.95));

    float hairMask = u_Maps.z >= 0 ? sampleSlot(u_Maps.z, v_UV, uvDx, uvDy).r : 1.0;

    // Decode per-material preset from u_Stylized.a (RimPower) and ShadowTint from u_Stylized.rgb (RimColor)
    vec3 shadowTint = u_Stylized.rgb;
    float preset = u_Stylized.a;
    float isFace = (preset < 1.5) ? 1.0 : 0.0;
    float isSkin = (preset >= 1.5 && preset < 2.5) ? 1.0 : 0.0;
    float isHair = (preset >= 2.5 && preset < 3.5) ? 1.0 : 0.0;
    float isEyes = (preset >= 4.5 && preset < 5.5) ? 1.0 : 0.0;
    float isEyeAdd = (preset >= 5.5) ? 1.0 : 0.0;

    if (isEyeAdd > 0.5) {
        // SourceEyeAdd (RecoveredEyeBlend.shader): additive anime eye catchlight
        vec3 mainL = u_Counts.x > 0 ? normalize(-u_Lights[0].directionRange.xyz) : vec3(0.0, 0.7, -0.7);
        float directional = 0.2 + 0.8 * clamp(dot(N, mainL), 0.0, 1.0);
        vec3 addCol = directional * base.rgb * 0.85;
        color = vec4(displayColor(addCol), base.a);
        entity = u_Entity.x;
        return;
    }

    float threshold = isEyes > 0.5 ? 0.15 : (isFace > 0.5 ? 0.30 : (isSkin > 0.5 ? 0.34 : (isHair > 0.5 ? 0.50 : 0.46)));
    float softness  = isEyes > 0.5 ? 0.10 : (isFace > 0.5 ? 0.28 : (isSkin > 0.5 ? 0.22 : (isHair > 0.5 ? 0.14 : 0.09)));
    float npr       = (isFace > 0.5 || isEyes > 0.5) ? 1.00 : (isSkin > 0.5 ? 0.92 : (isHair > 0.5 ? 0.88 : 0.60));
    float specStr   = isEyes > 0.5 ? 0.22 : (isFace > 0.5 ? 0.08 : (isSkin > 0.5 ? 0.12 : (isHair > 0.5 ? 0.36 : 0.35)));
    float skinScat  = (isFace > 0.5 || isSkin > 0.5) ? 0.25 : 0.0;
    float sheen     = (isFace < 0.5 && isSkin < 0.5 && isHair < 0.5 && isEyes < 0.5) ? 0.05 : 0.0;
    float rimStr    = isHair > 0.5 ? 0.08 : (isFace > 0.5 ? 0.025 : 0.03);
    float envStr    = (isFace > 0.5 || isEyes > 0.5) ? 0.16 : (isHair > 0.5 ? 0.18 : 0.38);

    vec3 direct = vec3(0.0);
    vec3 mainL = vec3(0.0, 0.7, -0.7);
    vec3 mainRad = vec3(1.0);
    for (int i = 0; i < 16; i++) {
        if (i >= u_Counts.x) break;
        Light light = u_Lights[i];
        vec3 L = normalize(-light.directionRange.xyz);
        float atten = 1.0;
        if (light.positionType.w > 0.5) {
            vec3 delta = light.positionType.xyz - v_Position;
            float dist = length(delta);
            L = delta / max(dist, 0.0001);
            float cutoff = pow(clamp(1.0 - pow(dist / light.directionRange.w, 4.0), 0.0, 1.0), 2.0);
            atten = cutoff / max(dist * dist, 0.01);
        }
        vec3 rad = light.colorIntensity.rgb * light.colorIntensity.a * atten;
        float vis = visibility(i, N, L);
        if (isFace > 0.5) vis = mix(0.65, 1.0, vis);
        if (i == 0) { mainL = L; mainRad = rad; }
        direct += evaluateHybridLight(base.rgb, N, V, strand, L, rad, vis,
            rough, metal, npr, shadowTint, threshold, softness, specStr, isHair, hairMask, skinScat, sheen);
    }

    float nv = clamp(dot(N, V), 0.0, 1.0);
    vec3 envDiff = sampleEnv(N) * u_Ground.a;
    vec3 indirectDiff = envDiff * base.rgb * (1.0 - metal) * ao * 0.58;
    vec3 envRefl = sampleEnv(reflect(-V, N)) * u_Ground.a;
    vec3 f0 = mix(vec3(0.04), base.rgb, metal);
    vec3 indirectSpec = envRefl * fresnelSchlick(f0, nv) * (1.0 - rough) * envStr * specStr * ao;
    float rim = pow(1.0 - nv, 4.0) * smoothstep(-0.3, 0.8, dot(N, mainL)) * rimStr;

    vec3 finalColor = max(direct + indirectDiff + indirectSpec + rim * mainRad + u_Emission.rgb, vec3(0.0));
    color = vec4(displayColor(finalColor), base.a);
    entity = u_Entity.x;
}
